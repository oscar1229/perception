/**
 * @file matchers/base.h
 * @brief Matcher interface shared by LightGlue and MNN.
 *
 * Mirrors python/matchers/__init__.py: every matcher exposes
 * match(feats0, feats1) -> (matches (M, 2) [idx0, idx1], scores (M,)).
 */

#ifndef MATCHERS_BASE_H  // NOLINT(build/header_guard): features/base.h is included below.
#define MATCHERS_BASE_H

#include <vector>

#include <opencv2/core.hpp>

#include "features/base.h"

struct Matches {
    cv::Mat indices;            ///< (M, 2) CV_32S, each row [kpt0_idx, kpt1_idx]
    std::vector<float> scores;  ///< (M)

    int size() const { return indices.rows; }
};

class Matcher {
public:
    virtual ~Matcher() = default;

    virtual Matches match(const Features& feats0, const Features& feats1) const = 0;
};

#endif  // MATCHERS_BASE_H
