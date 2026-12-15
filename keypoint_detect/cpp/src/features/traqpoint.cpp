#include "features/traqpoint.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <numeric>
#include <stdexcept>
#include <vector>

#include <opencv2/imgproc.hpp>

namespace {
constexpr int kRadius = 2;
constexpr float kTemperature = 0.1f;
constexpr float kNormEpsilon = 1e-12f;

void max_pool(const float* input, int height, int width, std::vector<float>& output,
                std::vector<float>& rows, std::vector<float>& line) {
    const size_t count = static_cast<size_t>(height) * width;
    const float ninf = -std::numeric_limits<float>::infinity();
    rows.assign(static_cast<size_t>(height + 2 * kRadius) * width, ninf);
    line.assign(static_cast<size_t>(width + 2 * kRadius), ninf);
    for (int y = 0; y < height; ++y) {
        std::copy_n(input + static_cast<size_t>(y) * width, width, line.data() + kRadius);
        float* row = rows.data() + static_cast<size_t>(y + kRadius) * width;
        std::copy_n(line.data(), width, row);
        for (int dx = 1; dx < 2 * kRadius + 1; ++dx) {
            const float* source = line.data() + dx;
            for (int x = 0; x < width; ++x) row[x] = std::max(row[x], source[x]);
        }
    }
    output.resize(count);
    for (int y = 0; y < height; ++y) {
        float* destination = output.data() + static_cast<size_t>(y) * width;
        std::copy_n(rows.data() + static_cast<size_t>(y) * width, width, destination);
        for (int dy = 1; dy < 2 * kRadius + 1; ++dy) {
            const float* source = rows.data() + static_cast<size_t>(y + dy) * width;
            for (int x = 0; x < width; ++x) destination[x] = std::max(destination[x], source[x]);
        }
    }
}

void simple_nms(const float* heatmap, int height, int width, std::vector<float>& work,
                std::vector<float>& pooled, std::vector<float>& rows, std::vector<float>& line,
                std::vector<uint8_t>& maxima, std::vector<uint8_t>& suppressed,
                std::vector<float>& output) {
    const size_t count = static_cast<size_t>(height) * width;
    work.resize(count);
    maxima.resize(count);
    suppressed.resize(count);
    max_pool(heatmap, height, width, pooled, rows, line);
    for (size_t i = 0; i < count; ++i) maxima[i] = heatmap[i] == pooled[i];
    for (int pass = 0; pass < 2; ++pass) {
        for (size_t i = 0; i < count; ++i) work[i] = maxima[i];
        max_pool(work.data(), height, width, pooled, rows, line);
        for (size_t i = 0; i < count; ++i) {
            suppressed[i] = pooled[i] > 0.0f;
            work[i] = suppressed[i] ? 0.0f : heatmap[i];
        }
        max_pool(work.data(), height, width, pooled, rows, line);
        for (size_t i = 0; i < count; ++i) maxima[i] |= !suppressed[i] && work[i] == pooled[i];
    }
    // Border maxima participate in suppression. Zero them only after both passes:
    // TraqPoint removes 3 pixels at the top/left and 2 at the bottom/right.
    output.assign(count, 0.0f);
    for (int y = kRadius + 1; y < height - kRadius; ++y) {
        for (int x = kRadius + 1; x < width - kRadius; ++x) {
            const size_t i = static_cast<size_t>(y) * width + x;
            if (maxima[i]) output[i] = heatmap[i];
        }
    }
}

float sample(const float* plane, int height, int width, int x, int y) {
    return x >= 0 && x < width && y >= 0 && y < height ? plane[y * width + x] : 0.0f;
}

float bilinear(const float* plane, int height, int width, float gx, float gy) {
    const float x = (gx + 1.0f) / 2.0f * (width - 1);
    const float y = (gy + 1.0f) / 2.0f * (height - 1);
    const int x0 = static_cast<int>(std::floor(x)), y0 = static_cast<int>(std::floor(y));
    const float west = (x0 + 1.0f) - x, east = x - x0;
    const float north = (y0 + 1.0f) - y, south = y - y0;
    return sample(plane, height, width, x0, y0) * (west * north)
            + sample(plane, height, width, x0 + 1, y0) * (east * north)
            + sample(plane, height, width, x0, y0 + 1) * (west * south)
            + sample(plane, height, width, x0 + 1, y0 + 1) * (east * south);
}

std::array<float, 4> cubic_coefficients(float t) {
    constexpr float a = -0.75f;  // PyTorch GridSample, not an OpenCV interpolation table.
    auto inner = [](float x) { return ((a + 2.0f) * x - (a + 3.0f)) * x * x + 1.0f; };
    auto outer = [](float x) { return ((a * x - 5.0f * a) * x + 8.0f * a) * x - 4.0f * a; };
    return {outer(t + 1.0f), inner(t), inner(1.0f - t), outer(2.0f - t)};
}

void sample_descriptors(const std::vector<float>& dense, int channels, int height, int width,
                        float gx, float gy, float* output) {
    const float x = (gx + 1.0f) / 2.0f * (width - 1);
    const float y = (gy + 1.0f) / 2.0f * (height - 1);
    const int x0 = static_cast<int>(std::floor(x)), y0 = static_cast<int>(std::floor(y));
    const auto wx = cubic_coefficients(x - x0), wy = cubic_coefficients(y - y0);
    float squared_norm = 0;
    for (int c = 0; c < channels; ++c) {
        const float* plane = dense.data() + static_cast<size_t>(c) * height * width;
        float value = 0;
        for (int row = 0; row < 4; ++row) {
            float horizontal = 0;
            for (int col = 0; col < 4; ++col) {
                horizontal += sample(plane, height, width, x0 + col - 1, y0 + row - 1) * wx[col];
            }
            value += horizontal * wy[row];
        }
        output[c] = value;
        squared_norm += value * value;
    }
    const float norm = std::max(std::sqrt(squared_norm), kNormEpsilon);
    for (int c = 0; c < channels; ++c) output[c] /= norm;
}
}  // namespace

TraqPoint::TraqPoint(int num_keypoints) : num_keypoints_(num_keypoints) {
    if (num_keypoints <= 0) {
        throw std::invalid_argument("TraqPoint requires num_keypoints > 0");
    }
}

void TraqPoint::validate_input_shape() const {
    if (input_c_ != 3 || input_h_ < 32 || input_w_ < 32 || input_h_ % 32 != 0 ||
        input_w_ % 32 != 0) {
        throw std::runtime_error("TraqPoint model must have RGB input with H/W divisible by 32");
    }
}

InputTensor TraqPoint::preprocess(const cv::Mat& image_bgr) const {
    if (num_keypoints_ > input_h_ * input_w_) {
        throw std::invalid_argument("TraqPoint num_keypoints exceeds the number of input pixels");
    }
    // Resize the uint8 image first, exactly as the NumPy demo does (INTER_AREA).
    cv::Mat resized;
    cv::resize(image_bgr, resized, {input_w_, input_h_}, 0, 0, cv::INTER_AREA);
    InputTensor input;
    input.data.resize(static_cast<size_t>(3) * input_h_ * input_w_);
    for (int c = 0; c < 3; ++c) {
        float* plane = input.data.data() + static_cast<size_t>(c) * input_h_ * input_w_;
        for (int y = 0; y < input_h_; ++y) {
            const auto* row = resized.ptr<cv::Vec3b>(y);
            for (int x = 0; x < input_w_; ++x) plane[y * input_w_ + x] = row[x][2 - c] / 255.0f;
        }
    }
    input.meta.orig_w = image_bgr.cols;
    input.meta.orig_h = image_bgr.rows;
    input.meta.scale_x = static_cast<double>(input_w_) / image_bgr.cols;
    input.meta.scale_y = static_cast<double>(input_h_) / image_bgr.rows;
    return input;
}

RawFeatures TraqPoint::postprocess(const std::vector<Ort::Value>& outputs) const {
    if (outputs.size() != 2 || !outputs[0].IsTensor() || !outputs[1].IsTensor()) {
        throw std::runtime_error("TraqPoint expects 2 FP32 outputs: heatmap, descriptor_map");
    }
    const auto heat_shape = tensor_shape(outputs[0]), desc_shape = tensor_shape(outputs[1]);
    if (heat_shape != std::vector<int64_t>{1, 1, input_h_, input_w_} ||
        desc_shape != std::vector<int64_t>{1, 256, input_h_ / 4, input_w_ / 4} ||
        outputs[0].GetTensorTypeAndShapeInfo().GetElementType() != ONNX_TENSOR_ELEMENT_DATA_TYPE_FLOAT ||
        outputs[1].GetTensorTypeAndShapeInfo().GetElementType() != ONNX_TENSOR_ELEMENT_DATA_TYPE_FLOAT) {
        throw std::runtime_error("TraqPoint outputs must be FP32 [1,1,H,W] and [1,256,H/4,W/4]");
    }
    const float* heatmap = outputs[0].GetTensorData<float>();
    const float* descriptor_map = outputs[1].GetTensorData<float>();
    const int channels = static_cast<int>(desc_shape[1]);
    const int map_h = static_cast<int>(desc_shape[2]), map_w = static_cast<int>(desc_shape[3]);
    const int pixels = input_h_ * input_w_, map_pixels = map_h * map_w;
    simple_nms(heatmap, input_h_, input_w_, nms_work_, nms_pooled_, pool_rows_, pool_line_,
                maxima_, suppressed_, nms_scores_);
    order_.resize(static_cast<size_t>(pixels));
    std::iota(order_.begin(), order_.end(), 0);
    const auto higher = [this](int a, int b) {
        return nms_scores_[a] != nms_scores_[b] ? nms_scores_[a] > nms_scores_[b] : a < b;
    };
    std::partial_sort(order_.begin(), order_.begin() + num_keypoints_, order_.end(), higher);

    // Normalize each dense 256-vector before interpolating; normalizing only sampled
    // descriptors is not equivalent to the original model.
    dense_descriptors_.resize(static_cast<size_t>(channels) * map_pixels);
    dense_norms_.assign(static_cast<size_t>(map_pixels), 0.0f);
    for (int c = 0; c < channels; ++c) {
        const float* plane = descriptor_map + static_cast<size_t>(c) * map_pixels;
        for (int i = 0; i < map_pixels; ++i) dense_norms_[i] += plane[i] * plane[i];
    }
    for (float& norm : dense_norms_) norm = std::max(std::sqrt(norm), kNormEpsilon);
    for (int c = 0; c < channels; ++c) {
        const size_t offset = static_cast<size_t>(c) * map_pixels;
        const float* plane = descriptor_map + offset;
        float* normalized = dense_descriptors_.data() + offset;
        for (int i = 0; i < map_pixels; ++i) normalized[i] = plane[i] / dense_norms_[i];
    }

    RawFeatures raw;
    raw.keypoints.create(num_keypoints_, 2, CV_32F);
    raw.descriptors.create(num_keypoints_, channels, CV_32F);
    raw.scores.resize(static_cast<size_t>(num_keypoints_));
    for (int k = 0; k < num_keypoints_; ++k) {
        const int index = order_[k], ix = index % input_w_, iy = index / input_w_;
        std::array<float, 25> patch;
        float maximum = -std::numeric_limits<float>::infinity();
        for (int dy = -2; dy <= 2; ++dy) {
            for (int dx = -2; dx <= 2; ++dx) {
                const float score = sample(heatmap, input_h_, input_w_, ix + dx, iy + dy);
                patch[(dy + 2) * 5 + dx + 2] = score;
                maximum = std::max(maximum, score);
            }
        }
        float sum = 0, residual_x = 0, residual_y = 0;
        for (int dy = -2; dy <= 2; ++dy) {
            for (int dx = -2; dx <= 2; ++dx) {
                const float weight = std::exp((patch[(dy + 2) * 5 + dx + 2] - maximum) / kTemperature);
                sum += weight;
                residual_x += weight * dx;
                residual_y += weight * dy;
            }
        }
        const float gx = (ix + residual_x / sum) / (input_w_ - 1) * 2.0f - 1.0f;
        const float gy = (iy + residual_y / sum) / (input_h_ - 1) * 2.0f - 1.0f;
        raw.scores[k] = bilinear(heatmap, input_h_, input_w_, gx, gy);
        raw.keypoints.at<float>(k, 0) = input_w_ * (gx + 1.0f) / 2.0f;
        raw.keypoints.at<float>(k, 1) = input_h_ * (gy + 1.0f) / 2.0f;
        sample_descriptors(dense_descriptors_, channels, map_h, map_w,
                            2.0f * (raw.keypoints.at<float>(k, 0) / (input_w_ - 1)) - 1.0f,
                            2.0f * (raw.keypoints.at<float>(k, 1) / (input_h_ - 1)) - 1.0f,
                            raw.descriptors.ptr<float>(k));
    }
    return raw;
}

std::vector<cv::Point2d> TraqPoint::keypoints_to_original(const cv::Mat& keypoints,
                                                        const ImageMeta& meta) const {
    std::vector<cv::Point2d> result;
    result.reserve(static_cast<size_t>(keypoints.rows));
    const float sx = static_cast<float>(meta.orig_w) / input_w_;
    const float sy = static_cast<float>(meta.orig_h) / input_h_;
    for (int i = 0; i < keypoints.rows; ++i) {
        result.emplace_back(keypoints.at<float>(i, 0) * sx, keypoints.at<float>(i, 1) * sy);
    }
    return result;
}

cv::Mat TraqPoint::normalize_keypoints(const cv::Mat& keypoints, const ImageMeta&) const {
    // TraqPoint LightGlue convention: model coordinates centered by (W/2,H/2)
    // and divided by max(W,H)/2. Requires a TraqPoint-specific LightGlue model.
    cv::Mat normalized(keypoints.rows, 2, CV_32F);
    const float scale = std::max(input_w_, input_h_) / 2.0f;
    for (int i = 0; i < keypoints.rows; ++i) {
        normalized.at<float>(i, 0) = (keypoints.at<float>(i, 0) - input_w_ / 2.0f) / scale;
        normalized.at<float>(i, 1) = (keypoints.at<float>(i, 1) - input_h_ / 2.0f) / scale;
    }
    return normalized;
}
