/**
 * @file matchers/lightglue.h
 * @brief LightGlue feature matcher — ONNX inference wrapper.
 *
 * Mirrors python/matchers/lightglue.py. Inputs are bound by name, not position:
 * the SuperPoint model uses (keypoints, descriptors) while the ALIKED model
 * uses (desc, kpts_n).
 */

#ifndef LIGHTGLUE_H
#define LIGHTGLUE_H

#include <string>

#include "matchers/base.h"
#include "ort_model.h"

class LightGlue : public Matcher {
public:
    explicit LightGlue(double filter_threshold);

    void load_model(const std::string& model_path, const std::string& provider, int num_threads);

    /// Descriptor dimension expected by the model, or -1 if the dim is dynamic.
    int descriptor_dim() const;

    Matches match(const Features& feats0, const Features& feats1) const override;

private:
    /// Mutual nearest neighbor matching + confidence filtering on the log assignment matrix.
    Matches postprocess(const cv::Mat& scores) const;

    double filter_threshold_;
    int capacity_ = -1;
    OrtModel model_;
};

#endif  // LIGHTGLUE_H
