/**
 * @file features/aliked.h
 * @brief ALIKED feature extractor — ONNX inference wrapper.
 *
 * Mirrors python/features/aliked.py: the ONNX model already contains keypoint
 * detection (NMS + Top-K) and descriptor sampling, so this class only does
 * letterbox preprocessing and coordinate mapping.
 */

#ifndef ALIKED_H
#define ALIKED_H

#include <vector>

#include "features/base.h"

class Aliked : public FeatureExtractor {
public:
    Aliked() = default;

protected:
    void validate_input_shape() const override;

    /// BGR image -> (1, 3, H, W) RGB tensor in [0, 1] (aspect-preserving letterbox).
    InputTensor preprocess(const cv::Mat& image_bgr) const override;

    /// Outputs (keypoints (1, N, 2), descriptors (1, N, D), kpt_scores (1, N)).
    RawFeatures postprocess(const std::vector<Ort::Value>& outputs) const override;

    /// Undo the letterbox: model coords -> original image coords.
    std::vector<cv::Point2d> keypoints_to_original(const cv::Mat& keypoints,
                                                    const ImageMeta& meta) const override;

    /// Original-image coords centered and divided by half of max(W, H).
    cv::Mat normalize_keypoints(const cv::Mat& keypoints, const ImageMeta& meta) const override;
};

#endif  // ALIKED_H
