/**
 * @file features/base.cpp
 * @brief FeatureExtractor: model loading, inference and the extract() pipeline.
 */

#include "features/base.h"

#include <algorithm>
#include <chrono>
#include <limits>
#include <stdexcept>
#include <string>
#include <vector>

namespace {
constexpr size_t kImageRank = 4;  // [B, C, H, W]
}  // namespace

std::vector<int64_t> tensor_shape(const Ort::Value& value) {
    return value.GetTensorTypeAndShapeInfo().GetShape();
}

void FeatureExtractor::load_model(const std::string& model_path, const std::string& provider,
                                    int num_threads) {
    std::lock_guard<std::mutex> lock(mutex_);
    model_ = OrtModel{};
    input_tensor_.clear();
    input_buffer_.clear();
    input_c_ = input_h_ = input_w_ = 0;
    model_.load(model_path, provider, num_threads);
    const std::vector<int64_t> shape = model_.input_shape(0);
    if (shape.size() != kImageRank || shape[0] != 1 || shape[1] <= 0 || shape[2] <= 0 ||
        shape[3] <= 0 || shape[1] > std::numeric_limits<int>::max() ||
        shape[2] > std::numeric_limits<int>::max() || shape[3] > std::numeric_limits<int>::max()) {
        throw std::runtime_error(model_path +
                                ": expected a static [1, C, H, W] image input shape");
    }
    if (shape[2] > std::numeric_limits<int>::max() / shape[3] / shape[1]) {
        throw std::runtime_error(model_path + ": image input is too large for pixel indexing");
    }
    input_c_ = static_cast<int>(shape[1]);
    input_h_ = static_cast<int>(shape[2]);
    input_w_ = static_cast<int>(shape[3]);

    validate_input_shape();

    // Pre-allocate input buffer and create reusable tensor
    const size_t input_size = static_cast<size_t>(input_c_) * input_h_ * input_w_;
    input_buffer_.resize(input_size);

    auto memory_info = Ort::MemoryInfo::CreateCpu(OrtArenaAllocator, OrtMemTypeDefault);
    const std::vector<int64_t> tensor_shape = {1, input_c_, input_h_, input_w_};
    input_tensor_.clear();
    input_tensor_.push_back(Ort::Value::CreateTensor<float>(
        memory_info, input_buffer_.data(), input_size,
        tensor_shape.data(), tensor_shape.size()));
}

std::vector<Ort::Value> FeatureExtractor::inference(const std::vector<float>& input_tensor) const {
    if (!model_.loaded()) {
        throw std::runtime_error("load_model() must be called before inference()");
    }

    if (input_tensor.size() != input_buffer_.size()) {
        throw std::invalid_argument("preprocess() produced " + std::to_string(input_tensor.size()) +
                                    " values, but the model requires " +
                                    std::to_string(input_buffer_.size()));
    }

    auto c0 = std::chrono::high_resolution_clock::now();
    std::copy(input_tensor.begin(), input_tensor.end(), input_buffer_.begin());
    auto c1 = std::chrono::high_resolution_clock::now();
    last_input_copy_ms_ = std::chrono::duration<double, std::milli>(c1 - c0).count();

    auto t0 = std::chrono::high_resolution_clock::now();
    auto outputs = model_.run(input_tensor_);
    auto t1 = std::chrono::high_resolution_clock::now();
    last_inference_ms_ = std::chrono::duration<double, std::milli>(t1 - t0).count();

    return outputs;
}

Features FeatureExtractor::extract(const cv::Mat& image_bgr) const {
    std::lock_guard<std::mutex> lock(mutex_);
    if (input_tensor_.empty()) {
        throw std::runtime_error("load_model() must succeed before extract()");
    }
    if (image_bgr.empty() || image_bgr.type() != CV_8UC3) {
        throw std::invalid_argument("extract() expects a non-empty 8-bit BGR image");
    }
    using Clock = std::chrono::high_resolution_clock;
    auto ms_since = [](Clock::time_point a, Clock::time_point b) {
        return std::chrono::duration<double, std::milli>(b - a).count();
    };

    const auto t_start = Clock::now();

    const auto t0 = Clock::now();
    const InputTensor input = preprocess(image_bgr);
    const auto t1 = Clock::now();

    const std::vector<Ort::Value> outputs = inference(input.data);
    const auto t2 = Clock::now();

    const RawFeatures raw = postprocess(outputs);
    const auto t3 = Clock::now();

    Features feats;
    feats.keypoints = keypoints_to_original(raw.keypoints, input.meta);
    feats.keypoints_norm = normalize_keypoints(raw.keypoints, input.meta);
    feats.descriptors = raw.descriptors;
    feats.scores = raw.scores;
    const auto t4 = Clock::now();

    feats.preprocess_ms = ms_since(t0, t1);
    feats.input_copy_ms = last_input_copy_ms_;
    feats.inference_ms = last_inference_ms_;
    feats.postprocess_ms = ms_since(t2, t3);
    feats.transform_ms = ms_since(t3, t4);
    feats.total_ms = ms_since(t_start, t4);
    return feats;
}
