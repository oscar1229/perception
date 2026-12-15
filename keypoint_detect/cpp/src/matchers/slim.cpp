#include "matchers/slim.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <limits>
#include <memory>
#include <numeric>
#include <sstream>
#include <stdexcept>
#include <utility>
#include <cstdint>

#include <opencv2/imgproc.hpp>

#include "slim_output.h"

namespace {

struct FloatTensor {
    std::vector<int64_t> shape;
    std::vector<float> values;
};

FloatTensor copy_float_tensor(const Ort::Value& value) {
    FloatTensor result;
    result.shape = tensor_shape(value);
    size_t count = 1;
    for (const int64_t dimension : result.shape) count *= static_cast<size_t>(dimension);
    const float* data = value.GetTensorData<float>();
    result.values.assign(data, data + count);
    return result;
}

std::vector<Ort::Value> float_inputs(const float* data, const std::vector<int64_t>& shape) {
    std::vector<Ort::Value> inputs;
    inputs.push_back(OrtModel::make_tensor(data, shape));
    return inputs;
}

std::vector<Ort::Value> pair_inputs(const FloatTensor& features0,
                                    const FloatTensor& features1) {
    std::vector<Ort::Value> inputs;
    inputs.push_back(OrtModel::make_tensor(features0.values.data(), features0.shape));
    inputs.push_back(OrtModel::make_tensor(features1.values.data(), features1.shape));
    return inputs;
}

struct CoarsePair {
    float confidence;
    int index0;
    int index1;
};

struct FineCandidate {
    float confidence;
    int coarse_index;
    int offset0;
    int offset1;
};

std::string shape_string(const std::vector<int64_t>& shape) {
    std::ostringstream stream;
    stream << '[';
    for (size_t i = 0; i < shape.size(); ++i) {
        if (i > 0) stream << ',';
        stream << shape[i];
    }
    stream << ']';
    return stream.str();
}

}  // namespace

const float* slim_detail::float_matrix_output(const std::vector<Ort::Value>& outputs, const char* stage,
                                            int64_t rows, int64_t cols) {
    const std::vector<int64_t> expected{rows, cols};
    const auto contract = [&] {
        return std::string("SLiM ") + stage + " expected one FP32 " + shape_string(expected);
    };
    if (outputs.size() != 1) {
        throw std::runtime_error(contract() + ", got " + std::to_string(outputs.size()) + " outputs");
    }
    if (!outputs.front().IsTensor()) throw std::runtime_error(contract() + ", got a non-tensor output");
    const auto info = outputs.front().GetTensorTypeAndShapeInfo();
    const auto shape = info.GetShape();
    if (info.GetElementType() != ONNX_TENSOR_ELEMENT_DATA_TYPE_FLOAT || shape != expected) {
        throw std::runtime_error(contract() + ", got ONNX element type " +
                                std::to_string(info.GetElementType()) + " " + shape_string(shape));
    }
    return outputs.front().GetTensorData<float>();
}

SlimMatcher::SlimMatcher(const SlimConfig& config, const RuntimeConfig& runtime)
    : config_(config) {
    if (config_.max_coarse_matches <= 0 ||
        config_.max_fine_matches <= 0 || config_.fine_temperature <= 0.0f ||
        config_.coarse_threshold < 0.0f ||
        config_.fine_threshold < 0.0f || config_.refine_batch_size <= 0) {
        throw std::invalid_argument("Invalid slim configuration");
    }
    // The ONNX stages run serially and share one SpaceMIT EP thread pool.
    frame_encoder_.load(config_.frame_encoder_model, runtime.provider, runtime.num_threads, /*share_ep_threads=*/true);
    pair_backbone_.load(config_.pair_backbone_model, runtime.provider, runtime.num_threads, /*share_ep_threads=*/true);
    coarse_.load(config_.coarse_model, runtime.provider, runtime.num_threads, /*share_ep_threads=*/true);
    if (config_.refine) {
        refine_.load(config_.refine_model, runtime.provider, runtime.num_threads, /*share_ep_threads=*/true);
    }

    const auto image_shape = frame_encoder_.input_shape(0);
    if (image_shape.size() != 4 || image_shape[0] != 1 || image_shape[1] != 1 ||
        image_shape[2] < 32 || image_shape[3] < 32 ||
        image_shape[2] % 32 != 0 || image_shape[3] % 32 != 0 ||
        image_shape[2] > std::numeric_limits<int>::max() ||
        image_shape[3] > std::numeric_limits<int>::max()) {
        throw std::runtime_error("SLiM frame_encoder requires static [1, 1, H, W] input with H and W divisible by 32");
    }
    input_size_ = cv::Size(static_cast<int>(image_shape[3]), static_cast<int>(image_shape[2]));
    const auto indices_shape = coarse_.input_shape(2);
    if (indices_shape.size() != 1 || indices_shape[0] <= 0 ||
        indices_shape[0] > std::numeric_limits<int>::max()) {
        throw std::runtime_error("SLiM coarse model must have a fixed candidate capacity");
    }
    for (size_t input = 3; input < 6; ++input) {
        if (coarse_.input_shape(input) != indices_shape) {
            throw std::runtime_error("SLiM coarse indices and masks must share the same candidate capacity");
        }
    }
    capacity_ = static_cast<int>(indices_shape[0]);
}

SlimMatcher::PreparedImage SlimMatcher::preprocess(const cv::Mat& image) const {
    if (image.empty() || image.type() != CV_8UC3) {
        throw std::invalid_argument("SLiM expects a non-empty 8-bit BGR image");
    }
    cv::Mat gray;
    cv::cvtColor(image, gray, cv::COLOR_BGR2GRAY);
    const double resize_scale = std::min(static_cast<double>(input_size_.width) / gray.cols,
                                        static_cast<double>(input_size_.height) / gray.rows);
    const int resized_w = (cvRound(gray.cols * resize_scale) / 8) * 8;
    const int resized_h = (cvRound(gray.rows * resize_scale) / 8) * 8;
    if (resized_w <= 0 || resized_h <= 0) {
        throw std::runtime_error("SLiM resize produced an empty image");
    }

    cv::Mat resized;
    cv::resize(gray, resized, cv::Size(resized_w, resized_h), 0.0, 0.0, cv::INTER_LINEAR);
    PreparedImage result;
    result.scale_x = static_cast<float>(image.cols) / resized_w;
    result.scale_y = static_cast<float>(image.rows) / resized_h;
    result.tensor.assign(static_cast<size_t>(input_size_.width) * input_size_.height, 0.0f);
    for (int y = 0; y < resized_h; ++y) {
        const uint8_t* row = resized.ptr<uint8_t>(y);
        float* destination = result.tensor.data() + static_cast<size_t>(y) * input_size_.width;
        for (int x = 0; x < resized_w; ++x) destination[x] = row[x] / 255.0f;
    }
    const int coarse_h = input_size_.height / 8;
    const int coarse_w = input_size_.width / 8;
    result.mask.resize(static_cast<size_t>(coarse_h) * coarse_w, false);
    for (int y = 0; y < resized_h / 8; ++y) {
        std::fill_n(result.mask.begin() + static_cast<size_t>(y) * coarse_w,
                    resized_w / 8, true);
    }
    return result;
}

std::vector<int64_t> SlimMatcher::select_candidates(const float* feature, int channels,
                                                    int height, int width,
                                                    const std::vector<bool>& mask) const {
    const size_t locations = static_cast<size_t>(height) * width;
    if (mask.size() != locations) throw std::invalid_argument("SLiM coarse mask shape mismatch");
    std::vector<float> norms(locations, 0.0f);
    std::vector<int64_t> valid;
    const auto capacity = static_cast<size_t>(capacity_);
    valid.reserve(std::min(capacity, locations));
    const float channel_scale = 1.0f / std::sqrt(static_cast<float>(channels));
    for (size_t location = 0; location < locations; ++location) {
        if (!mask[location]) continue;
        float squared_norm = 0.0f;
        for (int channel = 0; channel < channels; ++channel) {
            const float value = feature[static_cast<size_t>(channel) * locations + location];
            squared_norm += value * value;
        }
        norms[location] = std::sqrt(squared_norm) * channel_scale;
        if (std::isfinite(norms[location]) && norms[location] > 0.0f) {
            valid.push_back(static_cast<int64_t>(location));
        }
    }
    if (valid.size() <= capacity) return valid;

    std::vector<float> sorted_norms;
    sorted_norms.reserve(valid.size());
    for (const int64_t index : valid) sorted_norms.push_back(norms[static_cast<size_t>(index)]);
    const size_t threshold_index = sorted_norms.size() - capacity;
    std::nth_element(sorted_norms.begin(), sorted_norms.begin() + threshold_index,
                    sorted_norms.end());
    const float threshold = sorted_norms[threshold_index];

    std::vector<int64_t> selected;
    selected.reserve(capacity);
    std::vector<int64_t> tied;
    for (const int64_t index : valid) {
        const float score = norms[static_cast<size_t>(index)];
        if (score > threshold) selected.push_back(index);
        else if (score == threshold) tied.push_back(index);
    }
    const size_t remaining = capacity - selected.size();
    selected.insert(selected.end(), tied.begin(), tied.begin() + remaining);
    std::sort(selected.begin(), selected.end());
    return selected;
}

PointPairs SlimMatcher::match(const cv::Mat& image0, const cv::Mat& image1,
                                SlimProfile* profile) const {
    using Clock = std::chrono::steady_clock;
    using Milliseconds = std::chrono::duration<double, std::milli>;
    if (profile) *profile = {};
    const auto start_timer = [profile] {
        return profile ? Clock::now() : Clock::time_point{};
    };
    const auto record = [profile](double SlimProfile::*field, Clock::time_point start) {
        if (profile) profile->*field += Milliseconds(Clock::now() - start).count();
    };
    const auto run = [&](const OrtModel& model, std::vector<Ort::Value>& inputs,
                        double SlimProfile::*field) {
        const auto start = start_timer();
        auto outputs = model.run(inputs);
        record(field, start);
        return outputs;
    };
    const auto copy_feature = [&](const Ort::Value& tensor) {
        const auto start = start_timer();
        auto feature = copy_float_tensor(tensor);
        record(&SlimProfile::feature_copy_ms, start);
        return feature;
    };

    auto start = start_timer();
    const PreparedImage prepared0 = preprocess(image0);
    const PreparedImage prepared1 = preprocess(image1);
    record(&SlimProfile::preprocess_ms, start);
    const std::vector<int64_t> image_shape = {1, 1, input_size_.height, input_size_.width};
    auto encoder_input0 = float_inputs(prepared0.tensor.data(), image_shape);
    auto encoder_input1 = float_inputs(prepared1.tensor.data(), image_shape);
    const FloatTensor encoded0 = copy_feature(run(frame_encoder_, encoder_input0, &SlimProfile::encoder_ms).front());
    const FloatTensor encoded1 = copy_feature(run(frame_encoder_, encoder_input1, &SlimProfile::encoder_ms).front());

    auto backbone_inputs = pair_inputs(encoded0, encoded1);
    const auto backbone_outputs = run(pair_backbone_, backbone_inputs, &SlimProfile::backbone_ms);
    if (backbone_outputs.size() != 4) throw std::runtime_error("SLiM pair_backbone must return four feature maps");
    const FloatTensor coarse0 = copy_feature(backbone_outputs[0]);
    const FloatTensor coarse1 = copy_feature(backbone_outputs[1]);
    const FloatTensor fine0 = copy_feature(backbone_outputs[2]);
    const FloatTensor fine1 = copy_feature(backbone_outputs[3]);
    if (coarse0.shape.size() != 4 || coarse0.shape != coarse1.shape ||
        coarse0.shape[0] != 1 || coarse0.shape[1] <= 0 ||
        coarse0.shape[2] != input_size_.height / 8 || coarse0.shape[3] != input_size_.width / 8) {
        throw std::runtime_error("SLiM pair_backbone returned incompatible coarse features");
    }
    if (fine0.shape.size() != 4 || fine0.shape != fine1.shape ||
        fine0.shape[0] != 1 || fine0.shape[1] <= 0 ||
        fine0.shape[2] != input_size_.height || fine0.shape[3] != input_size_.width) {
        throw std::runtime_error("SLiM pair_backbone returned incompatible fine features");
    }
    const int channels = static_cast<int>(coarse0.shape[1]);
    const int coarse_h = static_cast<int>(coarse0.shape[2]);
    const int coarse_w = static_cast<int>(coarse0.shape[3]);
    start = start_timer();
    const auto indices0 = select_candidates(coarse0.values.data(), channels, coarse_h,
                                            coarse_w, prepared0.mask);
    const auto indices1 = select_candidates(coarse1.values.data(), channels, coarse_h,
                                            coarse_w, prepared1.mask);
    record(&SlimProfile::candidate_ms, start);
    if (profile) {
        profile->left_candidates = indices0.size();
        profile->right_candidates = indices1.size();
    }
    PointPairs result;
    if (indices0.empty() || indices1.empty()) return result;

    std::vector<int64_t> padded0(static_cast<size_t>(capacity_), 0);
    std::vector<int64_t> padded1(static_cast<size_t>(capacity_), 0);
    std::copy(indices0.begin(), indices0.end(), padded0.begin());
    std::copy(indices1.begin(), indices1.end(), padded1.begin());
    std::unique_ptr<bool[]> valid0(new bool[static_cast<size_t>(capacity_)]);
    std::unique_ptr<bool[]> valid1(new bool[static_cast<size_t>(capacity_)]);
    std::fill_n(valid0.get(), capacity_, false);
    std::fill_n(valid1.get(), capacity_, false);
    std::fill_n(valid0.get(), indices0.size(), true);
    std::fill_n(valid1.get(), indices1.size(), true);

    std::vector<Ort::Value> coarse_inputs;
    coarse_inputs.push_back(OrtModel::make_tensor(coarse0.values.data(), coarse0.shape));
    coarse_inputs.push_back(OrtModel::make_tensor(coarse1.values.data(), coarse1.shape));
    coarse_inputs.push_back(OrtModel::make_tensor(padded0.data(), {capacity_}));
    coarse_inputs.push_back(OrtModel::make_tensor(padded1.data(), {capacity_}));
    coarse_inputs.push_back(OrtModel::make_tensor(valid0.get(), {capacity_}));
    coarse_inputs.push_back(OrtModel::make_tensor(valid1.get(), {capacity_}));
    const auto coarse_outputs = run(coarse_, coarse_inputs, &SlimProfile::coarse_ms);
    start = start_timer();
    const float* confidence = slim_detail::float_matrix_output(coarse_outputs, "coarse", capacity_, capacity_);
    std::vector<CoarsePair> coarse_pairs;
    for (size_t i = 0; i < indices0.size(); ++i) {
        for (size_t j = 0; j < indices1.size(); ++j) {
            coarse_pairs.push_back({confidence[i * capacity_ + j], static_cast<int>(i),
                                    static_cast<int>(j)});
        }
    }
    const size_t coarse_top_k = std::min({static_cast<size_t>(config_.max_coarse_matches),
                                            indices0.size(), indices1.size()});
    if (coarse_top_k == 0) {
        record(&SlimProfile::coarse_filter_ms, start);
        return result;
    }
    std::partial_sort(coarse_pairs.begin(), coarse_pairs.begin() + coarse_top_k,
                        coarse_pairs.end(), [](const CoarsePair& a, const CoarsePair& b) {
                            return a.confidence > b.confidence;
                        });
    const float max_coarse_confidence = coarse_pairs.front().confidence;
    std::vector<CoarsePair> selected_coarse;
    selected_coarse.reserve(coarse_top_k);
    for (size_t i = 0; i < coarse_top_k; ++i) {
        if (coarse_pairs[i].confidence > max_coarse_confidence * config_.coarse_threshold) {
            selected_coarse.push_back(coarse_pairs[i]);
        }
    }
    record(&SlimProfile::coarse_filter_ms, start);
    if (profile) profile->coarse_pairs = selected_coarse.size();
    if (selected_coarse.empty()) return result;

    start = start_timer();
    const int fine_channels = static_cast<int>(fine0.shape[1]);
    const int fine_h = static_cast<int>(fine0.shape[2]);
    const int fine_w = static_cast<int>(fine0.shape[3]);
    constexpr int kWindow = 8;
    constexpr int kWindowArea = kWindow * kWindow;
    const float fine_scale = 1.0f / std::sqrt(static_cast<float>(fine_channels));
    const float inverse_temperature = 1.0f / config_.fine_temperature;
    const size_t fine_plane = static_cast<size_t>(fine_h) * fine_w;
    std::vector<std::vector<float>> fine_confidences(selected_coarse.size(),
                                                    std::vector<float>(kWindowArea * kWindowArea));
    float max_fine_confidence = 0.0f;
    for (size_t match = 0; match < selected_coarse.size(); ++match) {
        const CoarsePair& pair = selected_coarse[match];
        const int cell0 = static_cast<int>(indices0[static_cast<size_t>(pair.index0)]);
        const int cell1 = static_cast<int>(indices1[static_cast<size_t>(pair.index1)]);
        const int origin0_x = (cell0 % coarse_w) * 8;
        const int origin0_y = (cell0 / coarse_w) * 8;
        const int origin1_x = (cell1 % coarse_w) * 8;
        const int origin1_y = (cell1 / coarse_w) * 8;
        std::vector<float> logits(kWindowArea * kWindowArea);
        float row_max[kWindowArea];
        float col_max[kWindowArea];
        std::fill_n(row_max, kWindowArea, -std::numeric_limits<float>::infinity());
        std::fill_n(col_max, kWindowArea, -std::numeric_limits<float>::infinity());
        for (int y0 = 0; y0 < kWindow; ++y0) {
            for (int x0 = 0; x0 < kWindow; ++x0) {
                const int local0 = y0 * kWindow + x0;
                const size_t spatial0 = static_cast<size_t>(origin0_y + y0) * fine_w + origin0_x + x0;
                for (int y1 = 0; y1 < kWindow; ++y1) {
                    for (int x1 = 0; x1 < kWindow; ++x1) {
                        const int local1 = y1 * kWindow + x1;
                        const size_t spatial1 = static_cast<size_t>(origin1_y + y1) * fine_w + origin1_x + x1;
                        float dot = 0.0f;
                        for (int channel = 0; channel < fine_channels; ++channel) {
                            dot += fine0.values[static_cast<size_t>(channel) * fine_plane + spatial0] *
                                    fine1.values[static_cast<size_t>(channel) * fine_plane + spatial1];
                        }
                        const float score = dot * fine_scale * fine_scale * inverse_temperature;
                        logits[static_cast<size_t>(local0) * kWindowArea + local1] = score;
                        row_max[local0] = std::max(row_max[local0], score);
                        col_max[local1] = std::max(col_max[local1], score);
                    }
                }
            }
        }
        float row_sum[kWindowArea] = {};
        float col_sum[kWindowArea] = {};
        for (int i = 0; i < kWindowArea; ++i) {
            for (int j = 0; j < kWindowArea; ++j) {
                const float score = logits[static_cast<size_t>(i) * kWindowArea + j];
                row_sum[i] += std::exp(score - row_max[i]);
                col_sum[j] += std::exp(score - col_max[j]);
            }
        }
        for (int i = 0; i < kWindowArea; ++i) {
            for (int j = 0; j < kWindowArea; ++j) {
                const float score = logits[static_cast<size_t>(i) * kWindowArea + j];
                const float confidence_value = std::exp(score - row_max[i]) / row_sum[i] *
                                                std::exp(score - col_max[j]) / col_sum[j];
                fine_confidences[match][static_cast<size_t>(i) * kWindowArea + j] = confidence_value;
                max_fine_confidence = std::max(max_fine_confidence, confidence_value);
            }
        }
    }

    record(&SlimProfile::fine_score_ms, start);
    start = start_timer();
    const float fine_confidence_threshold = max_fine_confidence * config_.fine_threshold;
    // One bounded heap across all coarse windows. Its front is the weakest retained match.
    const auto stronger = [](const FineCandidate& a, const FineCandidate& b) {
        if (a.confidence != b.confidence) return a.confidence > b.confidence;
        if (a.coarse_index != b.coarse_index) return a.coarse_index < b.coarse_index;
        if (a.offset0 != b.offset0) return a.offset0 < b.offset0;
        return a.offset1 < b.offset1;
    };
    const size_t fine_limit = static_cast<size_t>(config_.max_fine_matches);
    std::vector<FineCandidate> candidates;
    for (size_t match = 0; match < selected_coarse.size(); ++match) {
        for (int i = 0; i < kWindowArea; ++i) {
            for (int j = 0; j < kWindowArea; ++j) {
                const float score = fine_confidences[match][static_cast<size_t>(i) * kWindowArea + j];
                if (!(score > fine_confidence_threshold)) continue;
                const FineCandidate candidate{score, static_cast<int>(match), i, j};
                if (candidates.size() == fine_limit) {
                    if (!stronger(candidate, candidates.front())) continue;
                    std::pop_heap(candidates.begin(), candidates.end(), stronger);
                    candidates.pop_back();
                }
                candidates.push_back(candidate);
                std::push_heap(candidates.begin(), candidates.end(), stronger);
            }
        }
    }
    std::sort_heap(candidates.begin(), candidates.end(), stronger);
    std::vector<float> input_points0;
    std::vector<float> input_points1;
    for (const FineCandidate& candidate : candidates) {
        const CoarsePair& pair = selected_coarse[candidate.coarse_index];
        const int cell0 = static_cast<int>(indices0[pair.index0]);
        const int cell1 = static_cast<int>(indices1[pair.index1]);
        input_points0.push_back((cell0 % coarse_w) * kWindow + candidate.offset0 % kWindow + 0.5f);
        input_points0.push_back((cell0 / coarse_w) * kWindow + candidate.offset0 / kWindow + 0.5f);
        input_points1.push_back((cell1 % coarse_w) * kWindow + candidate.offset1 % kWindow + 0.5f);
        input_points1.push_back((cell1 / coarse_w) * kWindow + candidate.offset1 / kWindow + 0.5f);
    }

    record(&SlimProfile::fine_filter_ms, start);
    if (config_.refine && !input_points0.empty()) {
        std::vector<float> refined_points1(input_points1.size());
        const size_t count = input_points0.size() / 2;
        for (size_t start = 0; start < count; start += static_cast<size_t>(config_.refine_batch_size)) {
            const size_t batch = std::min(static_cast<size_t>(config_.refine_batch_size), count - start);
            std::vector<Ort::Value> inputs;
            inputs.push_back(OrtModel::make_tensor(fine0.values.data(), fine0.shape));
            inputs.push_back(OrtModel::make_tensor(fine1.values.data(), fine1.shape));
            inputs.push_back(OrtModel::make_tensor(input_points0.data() + start * 2,
                                                    {static_cast<int64_t>(batch), 2}));
            inputs.push_back(OrtModel::make_tensor(input_points1.data() + start * 2,
                                                    {static_cast<int64_t>(batch), 2}));
            const auto outputs = run(refine_, inputs, &SlimProfile::refine_ms);
            if (profile) ++profile->refine_batches;
            const float* refined = slim_detail::float_matrix_output(outputs, "refine", static_cast<int64_t>(batch), 2);
            std::copy_n(refined, batch * 2, refined_points1.data() + start * 2);
        }
        input_points1.swap(refined_points1);
    }

    start = start_timer();
    const size_t final_count = input_points0.size() / 2;
    result.pts0.reserve(final_count);
    result.pts1.reserve(final_count);
    for (size_t i = 0; i < final_count; ++i) {
        result.pts0.emplace_back(input_points0[2 * i] * prepared0.scale_x,
                                input_points0[2 * i + 1] * prepared0.scale_y);
        result.pts1.emplace_back(input_points1[2 * i] * prepared1.scale_x,
                                input_points1[2 * i + 1] * prepared1.scale_y);
    }
    record(&SlimProfile::transform_ms, start);
    return result;
}
