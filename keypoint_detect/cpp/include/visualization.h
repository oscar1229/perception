/**
 * @file visualization.h
 * @brief Visualization utilities for keypoints and matches.
 *
 * Mirrors the visualization helpers in python/demo.py: black bottom padding for
 * side-by-side alignment, green match lines with keypoint dots, and a white gap.
 */

#ifndef VISUALIZATION_H
#define VISUALIZATION_H

#include <vector>

#include <opencv2/core.hpp>

constexpr int kVisGap = 30;  ///< white spacer width in pixels between side-by-side images

/// Pad the image with black at the bottom to reach target_h.
cv::Mat pad_to_height(const cv::Mat& image, int target_h);

/// Draw keypoints as filled circles on a copy of the image.
cv::Mat draw_keypoints(const cv::Mat& image, const std::vector<cv::Point2d>& keypoints);

/// Concatenate two images side by side and draw match lines with keypoints.
cv::Mat draw_matches(const cv::Mat& image0, const cv::Mat& image1,
                    const std::vector<cv::Point2d>& kpts0, const std::vector<cv::Point2d>& kpts1,
                    int gap = kVisGap);

/// Draw keypoints on both images and place them side by side.
cv::Mat draw_keypoint_pair(const cv::Mat& image0, const cv::Mat& image1,
                            const std::vector<cv::Point2d>& kpts0,
                            const std::vector<cv::Point2d>& kpts1, int gap = kVisGap);

#endif  // VISUALIZATION_H
