/**
 * @file matchers/mnn.h
 * @brief Mutual nearest neighbor (MNN) descriptor matcher.
 *
 * Mirrors python/matchers/mnn.py: training-free matcher for L2-normalized
 * descriptors of any dimension. Optional cosine-similarity and Lowe ratio
 * filters are applied to the nearest neighbors in both directions, then the
 * mutual check keeps pairs that survive in both.
 */

#ifndef MNN_H
#define MNN_H

#include <optional>

#include "matchers/base.h"

class Mnn : public Matcher {
public:
    Mnn(std::optional<double> min_similarity, std::optional<double> ratio_thresh);

    Matches match(const Features& feats0, const Features& feats1) const override;

private:
    /// Nearest neighbor per row of the similarity matrix, and whether it passes the filters.
    void find_nn(const cv::Mat& similarity, std::vector<int>& nn, std::vector<bool>& valid) const;

    std::optional<double> min_similarity_;
    std::optional<double> ratio_thresh_;
};

#endif  // MNN_H
