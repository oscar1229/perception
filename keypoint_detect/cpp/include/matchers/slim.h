/** @file matchers/slim.h
 *  Standalone SLiM image-pair matcher backed by exported ONNX stages.
 */
#ifndef SLIM_H
#define SLIM_H

#include <cstddef>

#include "config.h"
#include "ort_model.h"
#include "pipeline.h"

/// Per-image-pair timings (ms), excluding image loading and homography.
/// ONNX fields count model runs only; skipped stages remain zero.
struct SlimProfile {
    double preprocess_ms = 0.0;
    double encoder_ms = 0.0;
    double backbone_ms = 0.0;
    double feature_copy_ms = 0.0;
    double candidate_ms = 0.0;
    double coarse_ms = 0.0;
    double coarse_filter_ms = 0.0;
    double fine_score_ms = 0.0;
    double fine_filter_ms = 0.0;
    double refine_ms = 0.0;
    double transform_ms = 0.0;
    std::size_t left_candidates = 0;
    std::size_t right_candidates = 0;
    std::size_t coarse_pairs = 0;
    std::size_t refine_batches = 0;
};

class SlimMatcher {
public:
    SlimMatcher(const SlimConfig& config, const RuntimeConfig& runtime);

    cv::Size input_size() const { return input_size_; }
    int candidate_capacity() const { return capacity_; }
    /// When non-null, profile is reset and populated for this call only.
    PointPairs match(const cv::Mat& image0, const cv::Mat& image1,
                    SlimProfile* profile = nullptr) const;

private:
    struct PreparedImage {
        std::vector<float> tensor;
        std::vector<bool> mask;
        float scale_x = 1.0f;
        float scale_y = 1.0f;
    };

    PreparedImage preprocess(const cv::Mat& image) const;
    std::vector<int64_t> select_candidates(const float* feature, int channels,
                                            int height, int width,
                                            const std::vector<bool>& mask) const;

    SlimConfig config_;
    cv::Size input_size_;
    int capacity_ = 0;
    OrtModel frame_encoder_;
    OrtModel pair_backbone_;
    OrtModel coarse_;
    OrtModel refine_;
};

#endif  // SLIM_H
