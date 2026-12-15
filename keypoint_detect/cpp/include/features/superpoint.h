/**
 * @file features/superpoint.h
 * @brief SuperPoint feature extractor — ONNX inference wrapper.
 *
 * Mirrors python/features/superpoint.py: direct resize to the model input
 * size, BT.601 grayscale, NMS + border removal + Top-K, bilinear descriptor
 * sampling (align_corners=True), and [-1, 1] keypoint normalization.
 */

#ifndef SUPERPOINT_H
#define SUPERPOINT_H

#include <string>
#include <vector>

#include "features/base.h"

class SuperPoint : public FeatureExtractor {
public:
    SuperPoint(int num_keypoints, int nms_radius, int remove_borders);

protected:
    void validate_input_shape() const override;

    /// BGR image -> (1, 1, H, W) grayscale tensor in [0, 1] (direct resize).
    InputTensor preprocess(const cv::Mat& image_bgr) const override;

    /// Outputs (scores (1, H, W), descriptor_map (1, C, H/8, W/8)) ->
    /// NMS -> border removal -> Top-K -> descriptor sampling.
    RawFeatures postprocess(const std::vector<Ort::Value>& outputs) const override;

    /// Model coords -> original image coords (undo the direct resize).
    std::vector<cv::Point2d> keypoints_to_original(const cv::Mat& keypoints,
                                                    const ImageMeta& meta) const override;

    /// Model pixel coords -> [-1, 1] (LightGlue input for SuperPoint).
    cv::Mat normalize_keypoints(const cv::Mat& keypoints, const ImageMeta& meta) const override;

private:
    /// Bilinear sampling (F.grid_sample, align_corners=True) + L2 normalization -> (N, C).
    cv::Mat sample_descriptors(const float* descriptor_map, int channels, int map_h, int map_w,
                                const cv::Mat& keypoints) const;

    int num_keypoints_;
    int nms_radius_;
    int remove_borders_;

    // Scratch buffers reused across postprocess() calls; see greedy_nms().
    mutable std::vector<float> score_map_;
    mutable std::vector<int> nms_order_;
    mutable std::vector<int> kept_indices_;
    mutable std::vector<uint8_t> nms_suppressed_;

    // Scratch for descriptor sampling: per-point corner offsets/weights, and the
    // channel-major gather buffer that is transposed into the output.
    mutable std::vector<int> sample_idx_;
    mutable std::vector<float> sample_wx_;
    mutable std::vector<float> sample_wy_;
    mutable std::vector<float> sample_buf_;

public:
    struct PostprocessProfile {
        double copy_ms, nms_ms, pick_ms, desc_ms;
        double gather_ms, transpose_ms, norm_ms;
        std::string shape;
    };

    PostprocessProfile postprocess_profile() const {
        std::lock_guard<std::mutex> lock(mutex_);
        return {break_copy_ms_, break_nms_ms_, break_pick_ms_, break_desc_ms_,
                break_desc_gather_ms_, break_desc_transpose_ms_, break_desc_norm_ms_,
                break_desc_shape_};
    }

    // Legacy fields require caller synchronization with extract().
    // postprocess_profile() provides a synchronized snapshot for concurrent callers.
    mutable double break_copy_ms_ = 0.0;  ///< copy the score map out of the ORT output
    mutable double break_nms_ms_ = 0.0;   ///< greedy NMS
    mutable double break_pick_ms_ = 0.0;  ///< collect + sort kept keypoints
    mutable double break_desc_ms_ = 0.0;  ///< descriptor sampling + L2 norm
    mutable double break_desc_gather_ms_ = 0.0;
    mutable double break_desc_transpose_ms_ = 0.0;
    mutable double break_desc_norm_ms_ = 0.0;
    mutable std::string break_desc_shape_;
};

#endif  // SUPERPOINT_H
