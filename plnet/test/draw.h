// Drawing of plnet_demo results.
#ifndef DRAW_H
#define DRAW_H

#include <opencv2/core.hpp>
#include <string>
#include <vector>

#include "plnet/line_matcher.h"
#include "plnet/plnet.h"

struct View {
    cv::Mat color;
    PLNetResult features;
    std::vector<Line> lines;  // after the score / length filter
    std::vector<std::vector<int>> points_on_lines;
    double warmup_ms = 0;              // total wall time of the untimed warmup runs
    std::vector<PLNetTiming> timings;  // per-stage times of each timed run
};

// Lines (green) and keypoints (red); keypoints assigned to a line in yellow.
void draw_view(cv::Mat& canvas, const View& v, int dx);
// The two images side by side with their lines and keypoints.
cv::Mat draw_features(const View& v0, const View& v1);
cv::Mat draw_point_matches(const View& v0, const View& v1, const std::vector<PointMatch>& m);
// Matched lines share a color and are linked at their midpoints; others are gray.
cv::Mat draw_line_matches(const View& v0, const View& v1, const std::vector<int>& line_matches);
// Writes dir/name, throws when it cannot.
void save(const std::string& dir, const std::string& name, const cv::Mat& image);

#endif  // DRAW_H
