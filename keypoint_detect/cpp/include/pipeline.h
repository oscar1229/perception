/**
 * @file pipeline.h
 * @brief Factories that build extractors / matchers from the config, plus
 *        geometric verification of matches.
 *
 * To add a method: implement FeatureExtractor or Matcher, add its config
 * section to config.h / config.cpp, and register it in pipeline.cpp.
 */

#ifndef PIPELINE_H
#define PIPELINE_H

#include <memory>
#include <vector>

#include <opencv2/core.hpp>

#include "config.h"
#include "features/base.h"
#include "matchers/base.h"

/// Build the extractor named by cfg.pipeline.extractor, with its model loaded.
std::unique_ptr<FeatureExtractor> create_extractor(const Config& cfg);

/// Build the matcher named by cfg.pipeline.matcher, with its model loaded.
std::unique_ptr<Matcher> create_matcher(const Config& cfg);

class SlimMatcher;

/// Build the standalone matcher for extractor: none, matcher: slim.
/// Include matchers/slim.h to use the returned matcher.
std::unique_ptr<SlimMatcher> create_slim_matcher(const Config& cfg);

/// Matched keypoints in original image coordinates; pts0[i] matches pts1[i].
struct PointPairs {
    std::vector<cv::Point2d> pts0;
    std::vector<cv::Point2d> pts1;
};

/// Look up the keypoint coordinates of each match.
PointPairs matched_points(const Features& feats0, const Features& feats1, const Matches& matches);

/// Keep only the pairs whose keep flag is true.
PointPairs select_pairs(const PointPairs& pairs, const std::vector<bool>& keep);

struct Homography {
    cv::Mat H;                  ///< 3x3, maps image1 points to image0
    std::vector<bool> inliers;  ///< one flag per input pair
};

/// MAGSAC++ (cv::USAC_MAGSAC) homography from pts1 to pts0.
/// Throws if there are fewer than 4 pairs or estimation fails.
Homography estimate_homography(const PointPairs& pairs, const HomographyConfig& cfg);

#endif  // PIPELINE_H
