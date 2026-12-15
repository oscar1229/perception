/** @file features/traqpoint.h
 *  Dense TraqPoint ONNX network with native C++ sparse postprocessing.
 *  Input: RGB [1,3,H,W]. Outputs: heatmap [1,1,H,W], descriptor_map [1,256,H/4,W/4].
 */
#ifndef TRAQPOINT_H
#define TRAQPOINT_H

#include <cstdint>
#include <string>
#include <vector>

#include "features/base.h"

class TraqPoint : public FeatureExtractor {
public:
    explicit TraqPoint(int num_keypoints = 4096);

protected:
    void validate_input_shape() const override;

    InputTensor preprocess(const cv::Mat& image_bgr) const override;
    RawFeatures postprocess(const std::vector<Ort::Value>& outputs) const override;
    std::vector<cv::Point2d> keypoints_to_original(const cv::Mat& keypoints,
                                                const ImageMeta& meta) const override;
    cv::Mat normalize_keypoints(const cv::Mat& keypoints, const ImageMeta& meta) const override;

private:
    int num_keypoints_;
    mutable std::vector<float> pool_rows_;
    mutable std::vector<float> pool_line_;
    mutable std::vector<float> nms_work_;
    mutable std::vector<float> nms_pooled_;
    mutable std::vector<float> nms_scores_;
    mutable std::vector<uint8_t> maxima_;
    mutable std::vector<uint8_t> suppressed_;
    mutable std::vector<int> order_;
    mutable std::vector<float> dense_descriptors_;
    mutable std::vector<float> dense_norms_;
};

#endif  // TRAQPOINT_H
