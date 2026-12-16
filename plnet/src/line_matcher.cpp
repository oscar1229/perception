#include "plnet/line_matcher.h"

#include <algorithm>
#include <cmath>
#include <opencv2/geometry.hpp>

namespace {

// Thresholds of AirSLAM AssignPointsToLines / MatchLines.
constexpr float kMaxPointLineDistance = 3.f;  // px
constexpr float kEndpointRadiusSq = 9.f;       // px^2
constexpr int kMinSharedPoints = 2;
constexpr float kMinLineMatchScore = 0.8f;
constexpr double kRansacConfidence = 0.99;
constexpr int kRansacMaxIters = 1000;  // OpenCV default
constexpr size_t kMinFundamentalMatches = 8;

// Index of the first maximum, like Eigen's maxCoeff(&index).
int argmax_first(const int* values, size_t n, size_t stride, int& max_value) {
    int best = 0;
    max_value = values[0];
    for (size_t k = 1; k < n; ++k) {
        if (values[k * stride] > max_value) {
            max_value = values[k * stride];
            best = (int)k;
        }
    }
    return best;
}

}  // namespace

std::vector<PointMatch> match_points_mnn(const cv::Mat& desc0, const cv::Mat& desc1,
                                            float min_similarity) {
    std::vector<PointMatch> matches;
    if (desc0.empty() || desc1.empty()) return matches;

    cv::Mat similarity;
    cv::gemm(desc0, desc1, 1.0, cv::noArray(), 0.0, similarity, cv::GEMM_2_T);
    std::vector<int> best1(desc0.rows), best0(desc1.rows, -1);
    std::vector<float> best0_value(desc1.rows, -2.f);
    for (int i = 0; i < similarity.rows; ++i) {
        const float* row = similarity.ptr<float>(i);
        best1[i] = (int)(std::max_element(row, row + similarity.cols) - row);
        for (int j = 0; j < similarity.cols; ++j) {
            if (row[j] > best0_value[j]) {
                best0_value[j] = row[j];
                best0[j] = i;
            }
        }
    }
    for (int i = 0; i < similarity.rows; ++i) {
        const int j = best1[i];
        const float value = similarity.at<float>(i, j);
        if (best0[j] == i && value >= min_similarity) matches.push_back({i, j, value});
    }
    return matches;
}

std::vector<PointMatch> reject_outliers_fundamental(const std::vector<Keypoint>& kps0,
                                                    const std::vector<Keypoint>& kps1,
                                                    const std::vector<PointMatch>& matches,
                                                    float threshold_px) {
    if (matches.size() < kMinFundamentalMatches) return matches;
    std::vector<cv::Point2f> points0, points1;
    points0.reserve(matches.size());
    points1.reserve(matches.size());
    for (const PointMatch& m : matches) {
        points0.emplace_back(kps0[m.idx0].x, kps0[m.idx0].y);
        points1.emplace_back(kps1[m.idx1].x, kps1[m.idx1].y);
    }
    // MAGSAC++ (OpenCV USAC): marginalizes over the noise scale up to threshold_px,
    // so it is less sensitive to the threshold than plain RANSAC.
    std::vector<uchar> inliers;
    cv::findFundamentalMat(points0, points1, cv::USAC_MAGSAC, threshold_px, kRansacConfidence,
                            kRansacMaxIters, inliers);
    std::vector<PointMatch> kept;
    for (size_t k = 0; k < matches.size() && k < inliers.size(); ++k) {
        if (inliers[k]) kept.push_back(matches[k]);
    }
    return kept;
}

std::vector<std::vector<int>> assign_points_to_lines(const std::vector<Line>& lines,
                                                        const std::vector<Keypoint>& keypoints) {
    std::vector<std::vector<int>> relation(lines.size());
    for (size_t i = 0; i < lines.size(); ++i) {
        const float x1 = lines[i].x1, y1 = lines[i].y1, x2 = lines[i].x2, y2 = lines[i].y2;
        const float a = y2 - y1, b = x1 - x2, c = x2 * y1 - x1 * y2;
        const float norm = std::sqrt(a * a + b * b);
        if (norm <= 0.f) continue;
        const float min_x = std::min(x1, x2), max_x = std::max(x1, x2);
        const float min_y = std::min(y1, y2), max_y = std::max(y1, y2);
        const float line_sq = norm * norm;
        for (size_t j = 0; j < keypoints.size(); ++j) {
            const float px = keypoints[j].x, py = keypoints[j].y;
            if (px < min_x - kMaxPointLineDistance || px > max_x + kMaxPointLineDistance ||
                    py < min_y - kMaxPointLineDistance || py > max_y + kMaxPointLineDistance) {
                continue;
            }
            if (std::abs(a * px + b * py + c) / norm > kMaxPointLineDistance) continue;
            const float side1 = (x1 - px) * (x1 - px) + (y1 - py) * (y1 - py);
            const float side2 = (x2 - px) * (x2 - px) + (y2 - py) * (y2 - py);
            // Near an end point, or the projection falls between the two end points.
            if (side1 <= kEndpointRadiusSq || side2 <= kEndpointRadiusSq ||
                    (side1 < line_sq + side2 && side2 < line_sq + side1)) {
                relation[i].push_back((int)j);
            }
        }
    }
    return relation;
}

std::vector<int> match_lines(const std::vector<std::vector<int>>& points_on_lines0,
                                const std::vector<std::vector<int>>& points_on_lines1,
                                const std::vector<PointMatch>& point_matches,
                                size_t num_points0, size_t num_points1) {
    const size_t num_lines0 = points_on_lines0.size(), num_lines1 = points_on_lines1.size();
    std::vector<int> line_matches(num_lines0, -1);
    if (num_points0 == 0 || num_points1 == 0 || num_lines0 == 0 || num_lines1 == 0) {
        return line_matches;
    }

    std::vector<std::vector<int>> lines_of_point0(num_points0), lines_of_point1(num_points1);
    for (size_t l = 0; l < num_lines0; ++l) {
        for (int p : points_on_lines0[l]) lines_of_point0[p].push_back((int)l);
    }
    for (size_t l = 0; l < num_lines1; ++l) {
        for (int p : points_on_lines1[l]) lines_of_point1[p].push_back((int)l);
    }

    // shared[l0 * num_lines1 + l1] = number of point matches shared by the two lines.
    std::vector<int> shared(num_lines0 * num_lines1, 0);
    for (const PointMatch& m : point_matches) {
        for (int l0 : lines_of_point0[m.idx0]) {
            for (int l1 : lines_of_point1[m.idx1]) ++shared[l0 * num_lines1 + l1];
        }
    }

    std::vector<int> row_best(num_lines0);
    int unused = 0;
    for (size_t l0 = 0; l0 < num_lines0; ++l0) {
        row_best[l0] = argmax_first(&shared[l0 * num_lines1], num_lines1, 1, unused);
    }
    for (size_t l1 = 0; l1 < num_lines1; ++l1) {
        int count = 0;
        const int l0 = argmax_first(&shared[l1], num_lines0, num_lines1, count);
        if (count < kMinSharedPoints || row_best[l0] != (int)l1) continue;
        const size_t fewer = std::min(points_on_lines0[l0].size(), points_on_lines1[l1].size());
        if ((float)(count * count) / fewer < kMinLineMatchScore) continue;
        line_matches[l0] = (int)l1;
    }
    return line_matches;
}
