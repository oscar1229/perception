// SPDX-License-Identifier: GPL-3.0-or-later
#include "video/optical_frame.hpp"
#include "motion/optical_correction.hpp"
#ifdef EIS_DRM_MAPPING
#include "video/mapped_drm_frame.hpp"
#endif
#include <iostream>
#include <stdexcept>

extern "C" {
#include <libavutil/frame.h>
}

namespace eis {

std::optional<Eigen::Quaterniond> correct_frame(OpticalCorrection &optical, const AVFrame &source,
        const std::optional<Eigen::Quaterniond> &imu_pose, const Eigen::Quaterniond &target,
        int &mapping_failures) {
    if (!imu_pose) {
        optical.reset();
        return std::nullopt;
    }

    const AVFrame *cpu = &source;
#ifdef EIS_DRM_MAPPING
    std::optional<MappedDrmFrame> mapped;
#endif
    if (source.format == AV_PIX_FMT_DRM_PRIME) {
#ifdef EIS_DRM_MAPPING
        try {
            mapped.emplace(source, MappedDrmFrame::Planes::Luma);
            cpu = &mapped->view();
        } catch (const std::runtime_error &error) {
            optical.reset();
            if (++mapping_failures == 1)
                std::cerr << "Optical correction skipped for unmappable DRM frames: " << error.what() << '\n';
            return std::nullopt;
        }
#else
        optical.reset();
        if (++mapping_failures == 1)
            std::cerr << "Optical correction skipped: CPU access to DRM frames is unavailable\n";
        return std::nullopt;
#endif
    }

    const cv::Mat luma(cpu->height, cpu->width, CV_8U, cpu->data[0], cpu->linesize[0]);
    return optical.update(luma, imu_pose, target);
}

} // namespace eis
