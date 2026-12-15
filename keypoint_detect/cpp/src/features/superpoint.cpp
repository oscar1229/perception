/**
 * @file features/superpoint.cpp
 * @brief SuperPoint preprocessing, post-processing and coordinate transforms.
 */

#include "features/superpoint.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <limits>
#include <numeric>
#include <stdexcept>
#include <vector>

#include <opencv2/imgproc.hpp>

namespace {

constexpr double kGrayR = 0.299;  ///< BT.601 luma weights (same as the Python demo)
constexpr double kGrayG = 0.587;
constexpr double kGrayB = 0.114;
constexpr float kNormEpsilon = 1e-12f;
constexpr float kKeypointThreshold = 0.005f;  ///< SuperPoint default threshold

// Separable max_pool with -inf padding (optimized for RVV vectorization).
// Processes rows first, then columns; inner loops have no bounds checks and access
// contiguous memory, which GCC auto-vectorizes with RISC-V vector extensions.
std::vector<float> max_pool(const std::vector<float>& x, int h, int w, int radius) {
    const float ninf = -std::numeric_limits<float>::infinity();
    const int k = 2 * radius + 1;

    // Row pass: process each row with horizontal max filter
    std::vector<float> rows(static_cast<size_t>(h + 2 * radius) * w, ninf);
    std::vector<float> line(w + 2 * radius, ninf);

    for (int y = 0; y < h; ++y) {
        std::copy_n(&x[static_cast<size_t>(y) * w], w, &line[radius]);
        float* r = &rows[static_cast<size_t>(y + radius) * w];
        std::copy_n(line.data(), w, r);
        for (int d = 1; d < k; ++d) {
            const float* s = &line[d];
            for (int i = 0; i < w; ++i) {
                r[i] = s[i] > r[i] ? s[i] : r[i];
            }
        }
    }

    // Column pass: process each column with vertical max filter
    std::vector<float> out(static_cast<size_t>(h) * w);
    for (int y = 0; y < h; ++y) {
        float* o = &out[static_cast<size_t>(y) * w];
        std::copy_n(&rows[static_cast<size_t>(y) * w], w, o);
        for (int d = 1; d < k; ++d) {
            const float* s = &rows[static_cast<size_t>(y + d) * w];
            for (int i = 0; i < w; ++i) {
                o[i] = s[i] > o[i] ? s[i] : o[i];
            }
        }
    }
    return out;
}

// Greedy NMS: visit candidates by descending score, keep one unless an already-kept
// point lies within radius (Chebyshev distance). Border points still take part in
// suppression (as in simple_nms) but are never kept, so the result equals "zero the
// border, then top-k". Scratch buffers are owned by the caller and reused across
// calls: re-allocating ~1.4 MB per frame costs more than the NMS itself once the
// allocator stops recycling pages.
void greedy_nms(const float* scores, int h, int w, int radius, float threshold, int border,
                int max_keypoints, std::vector<int>& order, std::vector<uint8_t>& suppressed,
                std::vector<int>& kept) {
    order.clear();
    for (int i = 0; i < h * w; ++i) {
        if (scores[i] > threshold) order.push_back(i);
    }
    // Ties broken by index so the result does not depend on the sort.
    std::sort(order.begin(), order.end(), [&](int a, int b) {
        return scores[a] > scores[b] || (scores[a] == scores[b] && a < b);
    });

    suppressed.assign(static_cast<size_t>(h) * w, 0);
    kept.clear();
    const bool limited = max_keypoints > 0;
    for (int idx : order) {
        if (suppressed[idx]) continue;
        const int x = idx % w;
        const int y = idx / w;
        for (int yy = std::max(0, y - radius); yy <= std::min(h - 1, y + radius); ++yy) {
            uint8_t* row = suppressed.data() + static_cast<size_t>(yy) * w;
            std::fill(row + std::max(0, x - radius), row + std::min(w - 1, x + radius) + 1, 1);
        }
        if (x < border || x >= w - border || y < border || y >= h - border) continue;
        kept.push_back(idx);
        if (limited && static_cast<int>(kept.size()) >= max_keypoints) break;
    }
}

}  // namespace

SuperPoint::SuperPoint(int num_keypoints, int nms_radius, int remove_borders)
    : num_keypoints_(num_keypoints), nms_radius_(nms_radius), remove_borders_(remove_borders) {
    if (nms_radius < 0 || remove_borders < 0) {
        throw std::invalid_argument("SuperPoint requires non-negative NMS radius and border size");
    }
}

void SuperPoint::validate_input_shape() const {
    if (input_c_ != 1) {
        throw std::runtime_error("SuperPoint model must have a grayscale [1, 1, H, W] input, got " +
                                std::to_string(input_c_) + " channels");
    }
}

InputTensor SuperPoint::preprocess(const cv::Mat& image_bgr) const {
    cv::Mat resized;
    cv::resize(image_bgr, resized, {input_w_, input_h_});
    resized.convertTo(resized, CV_32FC3, 1.0 / 255.0);

    // RGB channel weights on a BGR image == the Python BT.601 grayscale.
    cv::Mat gray;
    cv::transform(resized, gray, cv::Matx13f(kGrayB, kGrayG, kGrayR));

    InputTensor input;
    input.data.assign(gray.ptr<float>(),
                        gray.ptr<float>() + static_cast<size_t>(input_h_ * input_w_));
    input.meta.orig_w = image_bgr.cols;
    input.meta.orig_h = image_bgr.rows;
    input.meta.scale_x = static_cast<double>(input_w_) / image_bgr.cols;
    input.meta.scale_y = static_cast<double>(input_h_) / image_bgr.rows;
    return input;
}

RawFeatures SuperPoint::postprocess(const std::vector<Ort::Value>& outputs) const {
    if (outputs.size() != 2) {
        throw std::runtime_error("SuperPoint model must have 2 outputs (scores, descriptor_map)");
    }
    const std::vector<int64_t> score_shape = tensor_shape(outputs[0]);
    const std::vector<int64_t> desc_shape = tensor_shape(outputs[1]);
    if (score_shape.size() != 3 || score_shape[0] != 1 || score_shape[1] <= 0 ||
        score_shape[2] <= 0 || desc_shape.size() != 4 || desc_shape[0] != 1 ||
        desc_shape[1] <= 0 || desc_shape[2] <= 0 || desc_shape[3] <= 0) {
        throw std::runtime_error("SuperPoint scores must have shape (1, H, W)");
    }
    const int map_h = static_cast<int>(score_shape[1]);
    const int map_w = static_cast<int>(score_shape[2]);

    using Clock = std::chrono::high_resolution_clock;
    auto ms_since = [](Clock::time_point a, Clock::time_point b) {
        return std::chrono::duration<double, std::milli>(b - a).count();
    };

    const auto p0 = Clock::now();

    // Copy scores into a reusable buffer; the ORT output is not kept alive for us.
    const float* score_data = outputs[0].GetTensorData<float>();
    score_map_.assign(score_data, score_data + static_cast<size_t>(map_h) * map_w);
    const auto p1 = Clock::now();

    // Greedy NMS with early termination; scratch buffers persist across calls.
    greedy_nms(score_map_.data(), map_h, map_w, nms_radius_, kKeypointThreshold,
                remove_borders_, num_keypoints_, nms_order_, nms_suppressed_, kept_indices_);
    const auto p2 = Clock::now();

    // kept_indices_ is already in descending-score order (visit order of the NMS).
    const int num_kept = static_cast<int>(kept_indices_.size());
    RawFeatures raw;
    raw.keypoints.create(num_kept, 2, CV_32F);
    raw.scores.resize(static_cast<size_t>(num_kept));
    const auto p3 = Clock::now();

    for (int i = 0; i < num_kept; ++i) {
        const int idx = kept_indices_[static_cast<size_t>(i)];
        raw.keypoints.at<float>(i, 0) = static_cast<float>(idx % map_w);
        raw.keypoints.at<float>(i, 1) = static_cast<float>(idx / map_w);
        raw.scores[static_cast<size_t>(i)] = score_map_[static_cast<size_t>(idx)];
    }

    raw.descriptors =
        sample_descriptors(outputs[1].GetTensorData<float>(), static_cast<int>(desc_shape[1]),
                            static_cast<int>(desc_shape[2]), static_cast<int>(desc_shape[3]),
                            raw.keypoints);
    const auto p4 = Clock::now();

    break_nms_ms_ = ms_since(p1, p2);
    break_pick_ms_ = ms_since(p2, p3);
    break_desc_ms_ = ms_since(p3, p4);
    break_copy_ms_ = ms_since(p0, p1);
    return raw;
}

cv::Mat SuperPoint::sample_descriptors(const float* descriptor_map, int channels, int map_h,
                                        int map_w, const cv::Mat& keypoints) const {
    const int num_keypoints = keypoints.rows;
    cv::Mat descriptors(num_keypoints, channels, CV_32F, cv::Scalar(0));
    if (num_keypoints == 0) return descriptors;

    // align_corners=True: pixel = (coord / size) * (map_size - 1).
    const double scale_x = static_cast<double>(map_w - 1) / input_w_;
    const double scale_y = static_cast<double>(map_h - 1) / input_h_;

    // Hoist the per-keypoint corner offsets and weights out of the channel loop.
    sample_idx_.resize(static_cast<size_t>(num_keypoints) * 4);
    sample_wx_.resize(static_cast<size_t>(num_keypoints));
    sample_wy_.resize(static_cast<size_t>(num_keypoints));
    for (int i = 0; i < num_keypoints; ++i) {
        const double grid_x = keypoints.at<float>(i, 0) * scale_x;
        const double grid_y = keypoints.at<float>(i, 1) * scale_y;
        const int x0 = static_cast<int>(std::floor(grid_x));
        const int y0 = static_cast<int>(std::floor(grid_y));
        const int x0c = std::clamp(x0, 0, map_w - 1);
        const int x1c = std::clamp(x0 + 1, 0, map_w - 1);
        const int y0c = std::clamp(y0, 0, map_h - 1);
        const int y1c = std::clamp(y0 + 1, 0, map_h - 1);
        int* idx = &sample_idx_[static_cast<size_t>(i) * 4];
        idx[0] = y0c * map_w + x0c;
        idx[1] = y0c * map_w + x1c;
        idx[2] = y1c * map_w + x0c;
        idx[3] = y1c * map_w + x1c;
        sample_wx_[static_cast<size_t>(i)] = static_cast<float>(grid_x - x0);
        sample_wy_[static_cast<size_t>(i)] = static_cast<float>(grid_y - y0);
    }

    // Channel-major gather: one 64x64 plane (16 KB) stays in L1 while every keypoint
    // samples from it, instead of touching 256 planes per keypoint. Writing straight
    // into the point-major output would stride a cache line per element, so gather
    // channel-major and transpose once below.
    const size_t plane = static_cast<size_t>(map_h) * map_w;
    sample_buf_.resize(static_cast<size_t>(channels) * num_keypoints);
    const auto g0 = std::chrono::high_resolution_clock::now();
    for (int c = 0; c < channels; ++c) {
        const float* ch_plane = descriptor_map + static_cast<size_t>(c) * plane;
        float* dst = sample_buf_.data() + static_cast<size_t>(c) * num_keypoints;
        for (int i = 0; i < num_keypoints; ++i) {
            const float wx = sample_wx_[static_cast<size_t>(i)];
            const float wy = sample_wy_[static_cast<size_t>(i)];
            const int* idx = &sample_idx_[static_cast<size_t>(i) * 4];
            const float v00 = ch_plane[idx[0]];
            const float v01 = ch_plane[idx[1]];
            const float v10 = ch_plane[idx[2]];
            const float v11 = ch_plane[idx[3]];
            // Same association order as before, so results stay bit-identical.
            dst[i] = v00 * (1 - wx) * (1 - wy) + v01 * wx * (1 - wy) + v10 * (1 - wx) * wy +
                    v11 * wx * wy;
        }
    }
    const auto g1 = std::chrono::high_resolution_clock::now();

    // Blocked transpose channel-major -> point-major, so both sides stay cache-resident.
    constexpr int kBlock = 16;
    for (int i0 = 0; i0 < num_keypoints; i0 += kBlock) {
        const int i1 = std::min(i0 + kBlock, num_keypoints);
        for (int c0 = 0; c0 < channels; c0 += kBlock) {
            const int c1 = std::min(c0 + kBlock, channels);
            for (int i = i0; i < i1; ++i) {
                float* out = descriptors.ptr<float>(i);
                for (int c = c0; c < c1; ++c) {
                    out[c] = sample_buf_[static_cast<size_t>(c) * num_keypoints + i];
                }
            }
        }
    }
    const auto g2 = std::chrono::high_resolution_clock::now();

    for (int i = 0; i < num_keypoints; ++i) {
        const float norm =
            std::max(static_cast<float>(cv::norm(descriptors.row(i))), kNormEpsilon);
        descriptors.row(i) /= norm;
    }
    const auto g3 = std::chrono::high_resolution_clock::now();

    auto ms = [](std::chrono::high_resolution_clock::time_point a,
                std::chrono::high_resolution_clock::time_point b) {
        return std::chrono::duration<double, std::milli>(b - a).count();
    };
    break_desc_gather_ms_ = ms(g0, g1);
    break_desc_transpose_ms_ = ms(g1, g2);
    break_desc_norm_ms_ = ms(g2, g3);
    break_desc_shape_ = std::to_string(channels) + "x" + std::to_string(map_h) + "x" +
                        std::to_string(map_w) + " pts=" + std::to_string(num_keypoints);
    return descriptors;
}

std::vector<cv::Point2d> SuperPoint::keypoints_to_original(const cv::Mat& keypoints,
                                                            const ImageMeta& meta) const {
    std::vector<cv::Point2d> original(static_cast<size_t>(keypoints.rows));
    for (int i = 0; i < keypoints.rows; ++i) {
        original[static_cast<size_t>(i)] = {keypoints.at<float>(i, 0) / meta.scale_x,
                                            keypoints.at<float>(i, 1) / meta.scale_y};
    }
    return original;
}

cv::Mat SuperPoint::normalize_keypoints(const cv::Mat& keypoints, const ImageMeta& /*meta*/) const {
    if (keypoints.empty()) return cv::Mat(0, 2, CV_32F);
    cv::Mat normalized;
    keypoints.convertTo(normalized, CV_32F);
    normalized.col(0) = normalized.col(0) * (2.0f / static_cast<float>(input_w_)) - 1.0f;
    normalized.col(1) = normalized.col(1) * (2.0f / static_cast<float>(input_h_)) - 1.0f;
    return normalized;
}
