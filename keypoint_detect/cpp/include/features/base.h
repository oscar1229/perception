/**
 * @file features/base.h
 * @brief Shared base class for ONNX feature extractors (SuperPoint / ALIKED).
 *
 * Mirrors python/features/base.py: the base class owns model loading, generic
 * ONNX inference and the extract() pipeline; subclasses implement the
 * model-specific preprocess / postprocess / coordinate transforms.
 */

#ifndef FEATURES_BASE_H  // NOLINT(build/header_guard): matchers/base.h also defines a base class.
#define FEATURES_BASE_H

#include <string>
#include <mutex>
#include <vector>

#include <opencv2/core.hpp>

#include "ort_model.h"

/// Output of FeatureExtractor::extract() (the Python feats dict).
struct Features {
    std::vector<cv::Point2d> keypoints;  ///< (N) original image coords [x, y]
    cv::Mat keypoints_norm;              ///< (N, 2) CV_32F, normalized coords for LightGlue
    cv::Mat descriptors;                 ///< (N, D) CV_32F, L2-normalized
    std::vector<float> scores;           ///< (N)

    // Per-stage wall time of the last extract() call, in ms. The stages cover the
    // whole call, so they add up to total_ms.
    double preprocess_ms = 0.0;    ///< resize + grayscale + build input tensor
    double input_copy_ms = 0.0;    ///< copy into the pre-allocated input buffer
    double inference_ms = 0.0;     ///< Session::Run only (what perf_test reports)
    double postprocess_ms = 0.0;   ///< NMS + top-k + descriptor sampling
    double transform_ms = 0.0;     ///< keypoints_to_original + normalize_keypoints
    double total_ms = 0.0;         ///< whole extract() call

    int size() const { return static_cast<int>(keypoints.size()); }
    int descriptor_dim() const { return descriptors.cols; }
};

/// Preprocessing parameters needed to map keypoints back (the Python meta).
struct ImageMeta {
    int orig_w = 0;
    int orig_h = 0;
    double scale_x = 1.0;  ///< model / original, x direction
    double scale_y = 1.0;  ///< model / original, y direction
    int pad_left = 0;
    int pad_top = 0;
};

/// Model input tensor (1, C, H, W) plus the meta describing how it was built.
struct InputTensor {
    std::vector<float> data;
    ImageMeta meta;
};

/// Features at model input resolution, batch dimension dropped.
struct RawFeatures {
    cv::Mat keypoints;          ///< (N, 2) CV_32F pixel coords [x, y] at model input resolution
    std::vector<float> scores;  ///< (N)
    cv::Mat descriptors;        ///< (N, D) CV_32F
};

class FeatureExtractor {
public:
    virtual ~FeatureExtractor() = default;

    /// Load the ONNX model and read input C / H / W from its input shape [B, C, H, W].
    void load_model(const std::string& model_path, const std::string& provider, int num_threads);

    /// Full pipeline for one BGR image. Calls and model reloads are serialized per instance.
    Features extract(const cv::Mat& image_bgr) const;

    /// Last model inference time (ms), updated by inference()
    double last_inference_ms() const {
        std::lock_guard<std::mutex> lock(mutex_);
        return last_inference_ms_;
    }

protected:
    /// Run ONNX inference using pre-allocated input buffer; returns all model outputs.
    std::vector<Ort::Value> inference(const std::vector<float>& input_tensor) const;

    virtual InputTensor preprocess(const cv::Mat& image_bgr) const = 0;
    virtual RawFeatures postprocess(const std::vector<Ort::Value>& outputs) const = 0;
    virtual std::vector<cv::Point2d> keypoints_to_original(const cv::Mat& keypoints,
                                                            const ImageMeta& meta) const = 0;
    virtual cv::Mat normalize_keypoints(const cv::Mat& keypoints, const ImageMeta& meta) const = 0;

    /// Validate model-specific input requirements after the common shape checks.
    virtual void validate_input_shape() const {}

    int input_c_ = 0;
    int input_h_ = 0;
    int input_w_ = 0;
    mutable double last_inference_ms_ = 0.0;
    mutable double last_input_copy_ms_ = 0.0;

    // Pre-allocated input buffer and tensor to avoid repeated CreateTensor calls
    mutable std::vector<float> input_buffer_;
    mutable std::vector<Ort::Value> input_tensor_;
    mutable std::mutex mutex_;

private:
    OrtModel model_;
};

/// Shape of an ONNX output tensor.
std::vector<int64_t> tensor_shape(const Ort::Value& value);

#endif  // FEATURES_BASE_H
