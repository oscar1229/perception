// SPDX-License-Identifier: GPL-3.0-or-later
#include "motion/optical_correction.hpp"
#include "video/optical_frame.hpp"

extern "C" {
#include <libavutil/frame.h>
#include <libavutil/hwcontext_drm.h>
}

#include <iostream>
#include <opencv2/core/version.hpp>
#if CV_VERSION_MAJOR >= 5
#include <opencv2/geometry/2d.hpp>
#endif
#include <opencv2/imgproc.hpp>
#include <stdexcept>

namespace {

void check(bool ok, const char *message) {
    if (!ok)
        throw std::runtime_error(message);
}

} // namespace

int main() {
    try {
        eis::Config config{};
        config.fx = config.fy = 220;
        config.cx = 320;
        config.cy = 240;
        config.field_limit = 1.8;
        config.distortion = {0.04, 0.02, -0.004, -0.002};
        eis::OpticalCorrection correction(config);

        cv::Mat first(480, 640, CV_8U), rotated;
        cv::RNG rng(42);
        rng.fill(first, cv::RNG::UNIFORM, 0, 256);
        cv::GaussianBlur(first, first, cv::Size(9, 9), 1.5);
        cv::warpAffine(first, rotated, cv::getRotationMatrix2D({320, 240}, -2, 1), first.size());

        const Eigen::Quaterniond pose(Eigen::AngleAxisd(0.4, Eigen::Vector3d::UnitX()));
        check(!correction.update(first, pose, pose), "First frame unexpectedly uses optical motion");
        auto adjusted = correction.update(rotated, pose, pose);
        const Eigen::Quaterniond expected =
            pose * Eigen::Quaterniond(Eigen::AngleAxisd(CV_PI / 180, Eigen::Vector3d::UnitZ()));
        check(adjusted && adjusted->angularDistance(expected) < 0.0015,
                "Optical correction did not compensate the known image rotation");

        const cv::Mat blank(first.size(), CV_8U, cv::Scalar(0));
        check(!correction.update(blank, pose, pose), "Optical correction accepted a blank frame");
        check(!correction.update(first, std::nullopt, pose), "Optical correction accepted a missing IMU pose");
        check(!correction.update(rotated, pose, pose), "Optical correction tracked across an IMU gap");
        // An invalid DMA-BUF is still passed to display and must fall back to IMU.
        AVDRMFrameDescriptor descriptor{};
        AVFrame drm{};
        drm.format = AV_PIX_FMT_DRM_PRIME;
        drm.width = first.cols;
        drm.height = first.rows;
        drm.data[0] = reinterpret_cast<uint8_t *>(&descriptor);
        int failures = 0;
        check(!eis::correct_frame(correction, drm, pose, pose, failures),
                "Unmappable DRM input should skip optical correction");
        check(failures == 1 && drm.data[0] == reinterpret_cast<uint8_t *>(&descriptor),
                "Optical fallback changed the decoder frame");

        AVFrame cpu{};
        cpu.format = AV_PIX_FMT_NV12;
        cpu.width = first.cols;
        cpu.height = first.rows;
        cpu.linesize[0] = static_cast<int>(first.step);
        cpu.data[0] = first.data;
        check(!eis::correct_frame(correction, cpu, pose, pose, failures),
                "Optical tracker bridged the unmappable DRM frame");
        cpu.data[0] = rotated.data;
        check(eis::correct_frame(correction, cpu, pose, pose, failures).has_value(),
                "Optical tracker did not recover on the next pair");
        check(!eis::correct_frame(correction, drm, std::nullopt, pose, failures) && failures == 1,
                "Missing IMU pose incorrectly attempted CPU mapping");
        return 0;
    } catch (const std::exception &error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
