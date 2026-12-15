/**
 * @file visualization.cpp
 * @brief Visualization utilities implementation.
 */

#include "visualization.h"

#include <algorithm>
#include <cmath>

#include <opencv2/imgproc.hpp>

namespace {
const cv::Scalar kDrawColor(0, 255, 0);
const cv::Scalar kSpacerColor(255, 255, 255);
constexpr int kPointRadius = 2;
}  // namespace

cv::Mat pad_to_height(const cv::Mat& image, int target_h) {
    if (image.rows >= target_h) return image.clone();
    cv::Mat padded;
    cv::copyMakeBorder(image, padded, 0, target_h - image.rows, 0, 0, cv::BORDER_CONSTANT,
                        cv::Scalar(0, 0, 0));
    return padded;
}

cv::Mat draw_keypoints(const cv::Mat& image, const std::vector<cv::Point2d>& keypoints) {
    cv::Mat vis = image.clone();
    for (const cv::Point2d& point : keypoints) {
        cv::circle(vis,
                    {static_cast<int>(std::round(point.x)), static_cast<int>(std::round(point.y))},
                    kPointRadius, kDrawColor, -1, cv::LINE_AA);
    }
    return vis;
}

cv::Mat draw_matches(const cv::Mat& image0, const cv::Mat& image1,
                    const std::vector<cv::Point2d>& kpts0, const std::vector<cv::Point2d>& kpts1,
                    int gap) {
    const int max_h = std::max(image0.rows, image1.rows);
    const cv::Mat img0 = pad_to_height(image0, max_h);
    const cv::Mat img1 = pad_to_height(image1, max_h);

    const cv::Mat spacer(max_h, gap, CV_8UC3, kSpacerColor);
    cv::Mat canvas;
    cv::hconcat(std::vector<cv::Mat>{img0, spacer, img1}, canvas);

    const int offset_x = img0.cols + gap;
    for (size_t i = 0; i < kpts0.size(); ++i) {
        const cv::Point p0(static_cast<int>(std::round(kpts0[i].x)),
                            static_cast<int>(std::round(kpts0[i].y)));
        const cv::Point p1(static_cast<int>(std::round(kpts1[i].x)) + offset_x,
                            static_cast<int>(std::round(kpts1[i].y)));
        cv::line(canvas, p0, p1, kDrawColor, 1, cv::LINE_AA);
        cv::circle(canvas, p0, kPointRadius, kDrawColor, -1, cv::LINE_AA);
        cv::circle(canvas, p1, kPointRadius, kDrawColor, -1, cv::LINE_AA);
    }
    return canvas;
}

cv::Mat draw_keypoint_pair(const cv::Mat& image0, const cv::Mat& image1,
                            const std::vector<cv::Point2d>& kpts0,
                            const std::vector<cv::Point2d>& kpts1, int gap) {
    const int max_h = std::max(image0.rows, image1.rows);
    const cv::Mat vis0 = pad_to_height(draw_keypoints(image0, kpts0), max_h);
    const cv::Mat vis1 = pad_to_height(draw_keypoints(image1, kpts1), max_h);
    const cv::Mat spacer(max_h, gap, CV_8UC3, kSpacerColor);
    cv::Mat canvas;
    cv::hconcat(std::vector<cv::Mat>{vis0, spacer, vis1}, canvas);
    return canvas;
}
