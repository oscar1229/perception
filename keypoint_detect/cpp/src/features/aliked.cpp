/**
 * @file features/aliked.cpp
 * @brief ALIKED preprocessing and coordinate transforms.
 */

#include "features/aliked.h"

#include <algorithm>
#include <cmath>
#include <stdexcept>
#include <vector>

#include <opencv2/imgproc.hpp>

void Aliked::validate_input_shape() const {
    if (input_c_ != 3) {
        throw std::runtime_error("ALIKED model must have an RGB [1, 3, H, W] input, got " +
                                std::to_string(input_c_) + " channels");
    }
}

InputTensor Aliked::preprocess(const cv::Mat& image_bgr) const {
    const int orig_w = image_bgr.cols;
    const int orig_h = image_bgr.rows;
    const double scale = std::min(static_cast<double>(input_w_) / orig_w,
                                    static_cast<double>(input_h_) / orig_h);
    const int new_w = std::clamp(static_cast<int>(std::round(orig_w * scale)), 1, input_w_);
    const int new_h = std::clamp(static_cast<int>(std::round(orig_h * scale)), 1, input_h_);
    const int pad_left = (input_w_ - new_w) / 2;
    const int pad_top = (input_h_ - new_h) / 2;

    // Convert to float before resizing, as the Python version does; resizing
    // the uint8 image first rounds the interpolated values and changes keypoints.
    cv::Mat rgb;
    cv::cvtColor(image_bgr, rgb, cv::COLOR_BGR2RGB);
    rgb.convertTo(rgb, CV_32FC3, 1.0 / 255.0);
    cv::Mat resized;
    cv::resize(rgb, resized, {new_w, new_h}, 0, 0, cv::INTER_LINEAR);

    cv::Mat canvas(input_h_, input_w_, CV_32FC3, cv::Scalar(0, 0, 0));
    resized.copyTo(canvas(cv::Rect(pad_left, pad_top, new_w, new_h)));

    // HWC -> CHW.
    InputTensor input;
    input.data.resize(static_cast<size_t>(3 * input_h_ * input_w_));
    for (int c = 0; c < 3; ++c) {
        float* plane = input.data.data() + static_cast<size_t>(c) * input_h_ * input_w_;
        for (int y = 0; y < input_h_; ++y) {
            const cv::Vec3f* row = canvas.ptr<cv::Vec3f>(y);
            for (int x = 0; x < input_w_; ++x) {
                plane[y * input_w_ + x] = row[x][c];
            }
        }
    }
    input.meta.orig_w = orig_w;
    input.meta.orig_h = orig_h;
    input.meta.scale_x = static_cast<double>(new_w) / orig_w;
    input.meta.scale_y = static_cast<double>(new_h) / orig_h;
    input.meta.pad_left = pad_left;
    input.meta.pad_top = pad_top;
    return input;
}

RawFeatures Aliked::postprocess(const std::vector<Ort::Value>& outputs) const {
    if (outputs.size() != 3) {
        throw std::runtime_error(
            "ALIKED model must have 3 outputs (keypoints, descriptors, kpt_scores)");
    }
    const std::vector<int64_t> kpt_shape = tensor_shape(outputs[0]);
    const std::vector<int64_t> desc_shape = tensor_shape(outputs[1]);
    const std::vector<int64_t> score_shape = tensor_shape(outputs[2]);
    if (kpt_shape.size() != 3 || kpt_shape[0] != 1 || kpt_shape[2] != 2 || kpt_shape[1] < 0 ||
        desc_shape.size() != 3 || desc_shape[0] != 1 || desc_shape[1] != kpt_shape[1] ||
        desc_shape[2] <= 0 || score_shape.size() != 2 || score_shape[0] != 1 ||
        score_shape[1] != kpt_shape[1]) {
        throw std::runtime_error("ALIKED outputs must be [1,N,2] keypoints, [1,N,D] descriptors and [1,N] scores");
    }
    const int num_keypoints = static_cast<int>(kpt_shape[1]);
    const int descriptor_dim = static_cast<int>(desc_shape[2]);

    RawFeatures raw;
    raw.keypoints = cv::Mat(num_keypoints, 2, CV_32F);
    std::copy_n(outputs[0].GetTensorData<float>(), static_cast<size_t>(num_keypoints * 2),
                raw.keypoints.ptr<float>());
    raw.descriptors = cv::Mat(num_keypoints, descriptor_dim, CV_32F);
    std::copy_n(outputs[1].GetTensorData<float>(),
                static_cast<size_t>(num_keypoints * descriptor_dim), raw.descriptors.ptr<float>());
    raw.scores.assign(outputs[2].GetTensorData<float>(),
                        outputs[2].GetTensorData<float>() + num_keypoints);
    return raw;
}

std::vector<cv::Point2d> Aliked::keypoints_to_original(const cv::Mat& keypoints,
                                                        const ImageMeta& meta) const {
    std::vector<cv::Point2d> original(static_cast<size_t>(keypoints.rows));
    for (int i = 0; i < keypoints.rows; ++i) {
        original[static_cast<size_t>(i)] = {
            (keypoints.at<float>(i, 0) - meta.pad_left) / meta.scale_x,
            (keypoints.at<float>(i, 1) - meta.pad_top) / meta.scale_y};
    }
    return original;
}

cv::Mat Aliked::normalize_keypoints(const cv::Mat& keypoints, const ImageMeta& meta) const {
    // LightGlue for ALIKED: kpts_n = (kpts - wh / 2) / (max(wh) / 2) on original coords.
    const std::vector<cv::Point2d> original = keypoints_to_original(keypoints, meta);
    const double half_max = std::max(meta.orig_w, meta.orig_h) / 2.0;
    cv::Mat normalized(keypoints.rows, 2, CV_32F);
    for (int i = 0; i < keypoints.rows; ++i) {
        normalized.at<float>(i, 0) = static_cast<float>(
            (original[static_cast<size_t>(i)].x - meta.orig_w / 2.0) / half_max);
        normalized.at<float>(i, 1) = static_cast<float>(
            (original[static_cast<size_t>(i)].y - meta.orig_h / 2.0) / half_max);
    }
    return normalized;
}
