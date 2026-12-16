// Point and line matching between two PLNet results, following AirSLAM
// (github.com/sair-lab/AirSLAM, src/line_processor.cc and src/point_matcher.cc):
//   1. match keypoints (here: mutual nearest neighbours on the descriptors),
//   2. reject outliers with a fundamental matrix estimated by MAGSAC++,
//   3. assign keypoints to the lines they lie on (AssignPointsToLines),
//   4. match lines by counting the point matches they share (MatchLines).
#ifndef LINE_MATCHER_H
#define LINE_MATCHER_H

#include <cstddef>
#include <opencv2/core.hpp>
#include <vector>

#include "plnet/plnet.h"

struct PointMatch {
    int idx0;
    int idx1;
    float similarity;  // dot product of the two L2-normalized descriptors
};

// Mutual nearest neighbours on L2-normalized descriptors (one CV_32F row each).
// Pairs with similarity below min_similarity are dropped.
std::vector<PointMatch> match_points_mnn(const cv::Mat& desc0, const cv::Mat& desc1,
                                            float min_similarity);

// Keep the matches consistent with a fundamental matrix, as AirSLAM
// PointMatcher::MatchingPoints does, but estimated with cv::USAC_MAGSAC
// (MAGSAC++) instead of cv::FM_RANSAC. threshold_px is MAGSAC's maximum
// noise scale. Returns the input when it has fewer than 8 matches.
std::vector<PointMatch> reject_outliers_fundamental(const std::vector<Keypoint>& kps0,
                                                    const std::vector<Keypoint>& kps1,
                                                    const std::vector<PointMatch>& matches,
                                                    float threshold_px);

// AirSLAM AssignPointsToLines: for each line, the indices of the keypoints within
// 3 px of the line and between its end points (or within 3 px of an end point).
std::vector<std::vector<int>> assign_points_to_lines(const std::vector<Line>& lines,
                                                        const std::vector<Keypoint>& keypoints);

// AirSLAM MatchLines: line i of image 0 matches line j of image 1 when they are
// mutual best by the number of shared point matches, share at least 2, and
// shared^2 / min(points on line i, points on line j) >= 0.8.
// Returns, for each line of image 0, the index of its match in image 1 or -1.
std::vector<int> match_lines(const std::vector<std::vector<int>>& points_on_lines0,
                                const std::vector<std::vector<int>>& points_on_lines1,
                                const std::vector<PointMatch>& point_matches,
                                size_t num_points0, size_t num_points1);

#endif  // LINE_MATCHER_H
