#include "draw.h"

#include <cmath>
#include <filesystem>  // NOLINT(build/c++17)
#include <iostream>
#include <opencv2/imgcodecs.hpp>
#include <opencv2/imgproc.hpp>
#include <stdexcept>

namespace fs = std::filesystem;

namespace {

cv::Scalar color_of(size_t k) {
    cv::Mat hsv(1, 1, CV_8UC3, cv::Scalar((int)(k * 47 % 180), 230, 255)), bgr;
    cv::cvtColor(hsv, bgr, cv::COLOR_HSV2BGR);
    const cv::Vec3b c = bgr.at<cv::Vec3b>(0, 0);
    return {(double)c[0], (double)c[1], (double)c[2]};
}

cv::Point to_px(float x, float y, int dx = 0) {
    return {(int)std::lround(x) + dx, (int)std::lround(y)};
}

// Side-by-side canvas; returns the x offset of the second image.
cv::Mat side_by_side(const cv::Mat& a, const cv::Mat& b, int& offset) {
    constexpr int kGap = 10;
    offset = a.cols + kGap;
    cv::Mat canvas(std::max(a.rows, b.rows), offset + b.cols, CV_8UC3, cv::Scalar(255, 255, 255));
    a.copyTo(canvas(cv::Rect(0, 0, a.cols, a.rows)));
    b.copyTo(canvas(cv::Rect(offset, 0, b.cols, b.rows)));
    return canvas;
}

// Lines (green) and keypoints (red); keypoints assigned to a line in yellow.
}  // namespace

void draw_view(cv::Mat& canvas, const View& v, int dx) {
    std::vector<bool> on_line(v.features.keypoints.size(), false);
    for (const auto& pts : v.points_on_lines) {
        for (int p : pts) on_line[p] = true;
    }
    for (const Line& l : v.lines) {
        cv::line(canvas, to_px(l.x1, l.y1, dx), to_px(l.x2, l.y2, dx), {0, 255, 0}, 2, cv::LINE_AA);
    }
    for (size_t p = 0; p < v.features.keypoints.size(); ++p) {
        const Keypoint& k = v.features.keypoints[p];
        const cv::Scalar c = on_line[p] ? cv::Scalar(0, 255, 255) : cv::Scalar(0, 0, 255);
        cv::circle(canvas, to_px(k.x, k.y, dx), 3, c, -1, cv::LINE_AA);
    }
}

cv::Mat draw_features(const View& v0, const View& v1) {
    int off = 0;
    cv::Mat canvas = side_by_side(v0.color, v1.color, off);
    draw_view(canvas, v0, 0);
    draw_view(canvas, v1, off);
    return canvas;
}

cv::Mat draw_point_matches(const View& v0, const View& v1, const std::vector<PointMatch>& m) {
    int off = 0;
    cv::Mat canvas = side_by_side(v0.color, v1.color, off);
    for (size_t k = 0; k < m.size(); ++k) {
        const Keypoint& p0 = v0.features.keypoints[m[k].idx0];
        const Keypoint& p1 = v1.features.keypoints[m[k].idx1];
        const cv::Scalar c = color_of(k);
        cv::line(canvas, to_px(p0.x, p0.y), to_px(p1.x, p1.y, off), c, 1, cv::LINE_AA);
        cv::circle(canvas, to_px(p0.x, p0.y), 3, c, -1, cv::LINE_AA);
        cv::circle(canvas, to_px(p1.x, p1.y, off), 3, c, -1, cv::LINE_AA);
    }
    return canvas;
}

// Matched lines share a color in both images and are linked at their midpoints.
// Unmatched lines are drawn thin in gray.
cv::Mat draw_line_matches(const View& v0, const View& v1, const std::vector<int>& line_matches) {
    int off = 0;
    cv::Mat canvas = side_by_side(v0.color, v1.color, off);
    const cv::Scalar gray(160, 160, 160);
    for (const Line& l : v0.lines) {
        cv::line(canvas, to_px(l.x1, l.y1), to_px(l.x2, l.y2), gray, 1, cv::LINE_AA);
    }
    for (const Line& l : v1.lines) {
        cv::line(canvas, to_px(l.x1, l.y1, off), to_px(l.x2, l.y2, off), gray, 1, cv::LINE_AA);
    }
    size_t k = 0;
    for (size_t i = 0; i < line_matches.size(); ++i) {
        if (line_matches[i] < 0) continue;
        const Line& a = v0.lines[i];
        const Line& b = v1.lines[line_matches[i]];
        const cv::Scalar c = color_of(k++);
        cv::line(canvas, to_px(a.x1, a.y1), to_px(a.x2, a.y2), c, 3, cv::LINE_AA);
        cv::line(canvas, to_px(b.x1, b.y1, off), to_px(b.x2, b.y2, off), c, 3, cv::LINE_AA);
        cv::line(canvas, to_px((a.x1 + a.x2) / 2, (a.y1 + a.y2) / 2),
                to_px((b.x1 + b.x2) / 2, (b.y1 + b.y2) / 2, off), c, 1, cv::LINE_AA);
    }
    return canvas;
}

void save(const std::string& dir, const std::string& name, const cv::Mat& image) {
    const std::string path = (fs::path(dir) / name).string();
    if (!cv::imwrite(path, image)) throw std::runtime_error("cannot write " + path);
    std::cout << "saved " << path << "\n";
}
