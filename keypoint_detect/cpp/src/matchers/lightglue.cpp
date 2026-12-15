/**
 * @file matchers/lightglue.cpp
 * @brief LightGlue inference and match post-processing.
 */

#include "matchers/lightglue.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <stdexcept>
#include <string>
#include <vector>

#include "matchers/mnn.h"

LightGlue::LightGlue(double filter_threshold) : filter_threshold_(filter_threshold) {
    if (!std::isfinite(filter_threshold) || filter_threshold < 0 || filter_threshold > 1) {
        throw std::invalid_argument("LightGlue filter threshold must be in [0, 1]");
    }
}

void LightGlue::load_model(const std::string& model_path, const std::string& provider,
                            int num_threads) {
    model_.load(model_path, provider, num_threads);
    capacity_ = -1;
    for (size_t i = 0; i < model_.input_names().size(); ++i) {
        const auto shape = model_.input_shape(i);
        if (shape.size() != 3 || shape[0] != 2 || shape[1] == 0 ||
            shape[1] > std::numeric_limits<int>::max()) {
            throw std::invalid_argument("LightGlue requires stacked [2, N, D] inputs");
        }
        if (shape[1] > 0) {
            if (capacity_ > 0 && capacity_ != shape[1]) {
                throw std::invalid_argument("LightGlue input keypoint capacities differ");
            }
            capacity_ = static_cast<int>(shape[1]);
        }
    }
}

int LightGlue::descriptor_dim() const {
    for (size_t i = 0; i < model_.input_names().size(); ++i) {
        if (model_.input_names()[i].rfind("desc", 0) == 0) {
            const std::vector<int64_t> shape = model_.input_shape(i);
            return shape.back() > 0 ? static_cast<int>(shape.back()) : -1;
        }
    }
    return -1;
}

Matches LightGlue::match(const Features& feats0, const Features& feats1) const {
    if (!model_.loaded()) {
        throw std::runtime_error("load_model() must be called before match()");
    }
    if (feats0.size() == 0 || feats1.size() == 0) {
        return {cv::Mat(0, 2, CV_32S), {}};
    }
    const int expected_dim = descriptor_dim();
    if ((expected_dim > 0 && feats0.descriptor_dim() != expected_dim) ||
        feats0.descriptor_dim() != feats1.descriptor_dim()) {
        throw std::invalid_argument(
            "LightGlue model expects " + std::to_string(expected_dim) + "-dim descriptors, got " +
            std::to_string(feats0.descriptor_dim()) +
            "; use a matching extractor model or the MNN matcher");
    }
    const int num_keypoints = capacity_ > 0 ? capacity_ : std::max(feats0.size(), feats1.size());
    const int descriptor_dim = feats0.descriptor_dim();

    const int counts[2] = {feats0.size(), feats1.size()};
    const cv::Mat kpts_list[2] = {feats0.keypoints_norm, feats1.keypoints_norm};
    const cv::Mat desc_list[2] = {feats0.descriptors, feats1.descriptors};
    for (int image = 0; image < 2; ++image) {
        const cv::Mat& kpts = kpts_list[image];
        const cv::Mat& desc = desc_list[image];
        if (counts[image] > num_keypoints || kpts.dims != 2 || kpts.type() != CV_32F ||
            kpts.rows != counts[image] || kpts.cols != 2 || desc.dims != 2 ||
            desc.type() != CV_32F || desc.rows != counts[image] ||
            desc.cols != descriptor_dim || descriptor_dim <= 0 ||
            !cv::checkRange(kpts) || !cv::checkRange(desc)) {
            throw std::invalid_argument(
                "LightGlue requires finite [N,2] keypoints and [N,D] descriptors within model capacity");
        }
    }
    // These exports have no attention mask. Only run them on batches of real points.
    if (counts[0] != num_keypoints || counts[1] != num_keypoints) {
        return Mnn(std::nullopt, std::nullopt).match(feats0, feats1);
    }

    std::vector<float> keypoints(static_cast<size_t>(2) * num_keypoints * 2);
    std::vector<float> descriptors(static_cast<size_t>(2) * num_keypoints * descriptor_dim);
    for (int image = 0; image < 2; ++image) {
        const cv::Mat& kpts = kpts_list[image];
        const cv::Mat& desc = desc_list[image];
        // Copy rows individually because callers can pass non-contiguous cv::Mat views.
        for (int row = 0; row < counts[image]; ++row) {
            const size_t offset = static_cast<size_t>(image) * num_keypoints + row;
            std::copy_n(kpts.ptr<float>(row), 2, keypoints.data() + offset * 2);
            std::copy_n(desc.ptr<float>(row), descriptor_dim,
                        descriptors.data() + offset * descriptor_dim);
        }
    }

    // Bind inputs by name: "desc*" gets descriptors, "keypoints"/"kpts*" gets keypoints.
    std::vector<Ort::Value> inputs;
    for (const std::string& name : model_.input_names()) {
        if (name.rfind("desc", 0) == 0) {
            inputs.push_back(
                OrtModel::make_tensor(descriptors.data(), {2, num_keypoints, descriptor_dim}));
        } else if (name.rfind("keypoints", 0) == 0 || name.rfind("kpts", 0) == 0) {
            inputs.push_back(OrtModel::make_tensor(keypoints.data(), {2, num_keypoints, 2}));
        } else {
            throw std::invalid_argument("Unexpected LightGlue input name: " + name);
        }
    }
    const std::vector<Ort::Value> outputs = model_.run(inputs);

    if (outputs.size() != 1 ||
        tensor_shape(outputs[0]) != std::vector<int64_t>{1, num_keypoints, num_keypoints}) {
        throw std::runtime_error("LightGlue output must be [1, N, N] log assignment scores");
    }
    cv::Mat scores(num_keypoints, num_keypoints, CV_32F);
    std::copy_n(outputs[0].GetTensorData<float>(), scores.total(), scores.ptr<float>());
    return postprocess(scores);
}

Matches LightGlue::postprocess(const cv::Mat& scores) const {
    const int num_keypoints = scores.rows;
    const int num_candidates = scores.cols;

    // Image 0 -> image 1: best column per row, and the reverse.
    std::vector<int> best_0to1(static_cast<size_t>(num_keypoints));
    std::vector<float> best_score_0to1(static_cast<size_t>(num_keypoints));
    std::vector<int> best_1to0(static_cast<size_t>(num_candidates));
    for (int row = 0; row < num_keypoints; ++row) {
        const float* row_ptr = scores.ptr<float>(row);
        const int best =
            static_cast<int>(std::max_element(row_ptr, row_ptr + num_candidates) - row_ptr);
        best_0to1[static_cast<size_t>(row)] = best;
        best_score_0to1[static_cast<size_t>(row)] = row_ptr[best];
    }
    for (int col = 0; col < num_candidates; ++col) {
        int best_row = 0;
        float best_value = scores.at<float>(0, col);
        for (int row = 1; row < num_keypoints; ++row) {
            if (scores.at<float>(row, col) > best_value) {
                best_value = scores.at<float>(row, col);
                best_row = row;
            }
        }
        best_1to0[static_cast<size_t>(col)] = best_row;
    }

    std::vector<cv::Vec2i> kept;
    Matches matches;
    for (int i = 0; i < num_keypoints; ++i) {
        const int match = best_0to1[static_cast<size_t>(i)];
        const bool is_mutual = best_1to0[static_cast<size_t>(match)] == i;
        const float confidence = std::exp(best_score_0to1[static_cast<size_t>(i)]);
        if (is_mutual && confidence > filter_threshold_) {
            kept.emplace_back(i, match);
            matches.scores.push_back(confidence);
        }
    }
    matches.indices = cv::Mat(static_cast<int>(kept.size()), 2, CV_32S, kept.data()).clone();
    if (kept.empty()) {
        matches.indices = cv::Mat(0, 2, CV_32S);
    }
    return matches;
}
