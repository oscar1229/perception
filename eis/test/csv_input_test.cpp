// SPDX-License-Identifier: GPL-3.0-or-later
#include "input/frames_csv.hpp"
#include "input/imu_csv.hpp"
#include <cmath>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>

namespace {

void check(bool ok, const char *message) {
    if (!ok)
        throw std::runtime_error(message);
}

template <class F> void require_throws(F &&f, const char *message) {
    bool thrown = false;
    try {
        f();
    } catch (const std::exception &) {
        thrown = true;
    }
    check(thrown, message);
}

void write_text(const std::filesystem::path &path, const char *text) {
    std::ofstream file(path);
    file << text;
}

} // namespace

int main(int argc, char **argv) {
    if (argc != 2)
        return 2;
    const std::filesystem::path dir = argv[1];
    std::filesystem::create_directories(dir);
    const auto frames_path = dir / "frames.csv";
    const auto imu_path = dir / "imu.csv";
    const auto bad_frames = dir / "bad_frames.csv";
    const auto bad_imu = dir / "bad_imu.csv";
    try {
        write_text(frames_path,
                   "frame,exposure_ns,pts_us,eis_source_width\n"
                   "0,1000000000,0,1920\n"
                   "1,1016640000,16640,1920\n"
                   "2,1049920000,49920,1920\n");
        eis::FrameCsvReader frames(frames_path);
        check(frames.first_exposure_ns() == 1000000000, "Wrong first exposure");
        auto f0 = frames.next();
        auto f1 = frames.next();
        auto f2 = frames.next();
        check(f0 && f0->frame == 0 && f0->pts_ms == 0 && f0->exposure_ns == 1000000000, "Bad frame 0");
        check(f1 && f1->frame == 1 && std::abs(f1->pts_ms - 16.64) < 1e-9, "Bad frame 1");
        check(f2 && f2->frame == 2 && std::abs(f2->pts_ms - 49.92) < 1e-9,
              "Dropped frame PTS not preserved");
        check(!frames.next(), "Reader must end after last row");

        write_text(bad_frames, "frame,exposure_ns,pts_us\n0,1000,0\n2,2000,1000\n");
        require_throws(
            [&] {
                eis::FrameCsvReader bad(bad_frames);
                bad.next();
                bad.next();
            },
            "Non-contiguous frame numbers must be rejected");

        write_text(bad_frames, "frame,exposure_ns,pts_us\n0,2000,0\n1,2000,1000\n");
        require_throws(
            [&] {
                eis::FrameCsvReader bad(bad_frames);
                bad.next();
                bad.next();
            },
            "Non-increasing exposure must be rejected");

        write_text(bad_frames, "frame,exposure_ns\n0,1000\n");
        require_throws([&] { eis::FrameCsvReader bad(bad_frames); }, "Short header must be rejected");

        write_text(imu_path,
                   "imu_ns,camera_ns,gx_rad_s,gy_rad_s,gz_rad_s,ax_m_s2,ay_m_s2,az_m_s2\n"
                   "9000000,1000000,0.1,0.2,0.3,0,0,-9.81\n"
                   "9000000,2000000,0.4,0.5,0.6,0,0,-9.81\n"
                   "9000000,3664000,0.7,0.8,0.9,0,0,-9.81\n"
                   "9000000,18304000,1.0,1.1,1.2,0,0,-9.81\n");
        eis::ImuCsvReader imu(imu_path, 1000000);
        auto s0 = imu.read_through(5);
        check(s0 && s0->time_ms == 0 && s0->gyro_rad_s.x() == 0.1 && s0->accel.z() == -9.81,
              "IMU CSV must use camera_ns relative to epoch");
        auto s1 = imu.read_through(1.0);
        check(s1 && std::abs(s1->time_ms - 1.0) < 1e-9, "Wrong second sample time");
        check(!imu.read_through(1.5), "Reader returned sample past cutoff");
        auto s2 = imu.read_through(3);
        check(s2 && std::abs(s2->time_ms - 2.664) < 1e-9 && s2->gyro_rad_s.y() == 0.8, "Wrong third sample");
        auto s3 = imu.read_through(20);
        check(s3 && std::abs(s3->time_ms - 17.304) < 1e-9, "Long gap sample not read");
        check(!imu.read_through(20), "Reader must end after last sample");

        write_text(bad_imu,
                   "imu_ns,camera_ns,gx_rad_s,gy_rad_s,gz_rad_s,ax_m_s2,ay_m_s2,az_m_s2\n"
                   "0,2000000,0,0,0,0,0,-9.81\n"
                   "0,2000000,0,0,0,0,0,-9.81\n");
        require_throws(
            [&] {
                eis::ImuCsvReader bad(bad_imu, 0);
                bad.read_through(100);
                bad.read_through(100);
            },
            "Non-increasing camera_ns must be rejected");

        write_text(bad_imu, "imu_ns,camera_ns,gx_rad_s\n0,1000,0\n");
        require_throws([&] { eis::ImuCsvReader bad(bad_imu, 0); }, "Short IMU header must be rejected");

        std::cout << "CSV reader tests passed\n";
        return 0;
    } catch (const std::exception &error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
