// SPDX-License-Identifier: GPL-3.0-or-later
#include "input/config.hpp"
#include <cmath>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <nlohmann/json.hpp>
#include <stdexcept>

namespace {

void check(bool ok, const char *message) {
    if (!ok)
        throw std::runtime_error(message);
}

void require_rejected(const nlohmann::json &json, const std::filesystem::path &path) {
    std::ofstream(path) << json.dump(2);
    bool rejected = false;
    try {
        eis::load_run_config(path);
    } catch (const std::exception &) {
        rejected = true;
    }
    check(rejected, "Accepted invalid CSV input config");
}

} // namespace

int main(int argc, char **argv) {
    if (argc != 3)
        return 2;
    const std::filesystem::path config_path = argv[1];
    const std::filesystem::path scratch = std::filesystem::absolute(argv[2]);
    try {
        const auto run = eis::load_run_config(config_path);
        const auto base = std::filesystem::absolute(config_path).parent_path();
        check(run.frames_csv == (base / "../data/EDU-20261224-173347/frames.csv").lexically_normal(),
              "frames_csv path was not resolved");
        check(run.imu_csv == (base / "../data/EDU-20261224-173347/imu.csv").lexically_normal(),
              "imu_csv path was not resolved");
        check(run.imu_json.empty(), "CSV config must not set imu_json");
        check(run.processing.offsets.empty(), "CSV config must use identity synchronization");
        check(run.processing.fps == 60 && run.processing.imu_hz == 600, "Wrong nominal rates");
        check(run.processing.input_width == 640 && run.processing.input_height == 400,
              "Wrong input size");
        check(run.processing.output_width == 640 && run.processing.output_height == 400,
              "Wrong output size");
        check(std::abs(run.processing.fx - 601.13111317 / 3) < 1e-6 &&
                  std::abs(run.processing.fy - 601.14943773 / 3) < 1e-6 &&
                  std::abs(run.processing.cx - 988.86697937 / 3) < 1e-6 &&
                  std::abs(run.processing.cy - 595.77772195 / 3) < 1e-6,
              "Scaled intrinsics were not read");
        check(run.processing.readout_ms == 0, "Global shutter must use zero readout");
        check(run.processing.field_limit > 1.15 && run.processing.field_limit < 1.25,
              "Field limit should cover the 66-67 degree half diagonal");
        check(run.processing.zoom == 1.3 && run.processing.adaptive_zoom_window_ms == 4000 &&
                  run.processing.zoom_step_percent == 3,
              "Dynamic maximum zoom was not configured");
        check(run.render_mode == eis::RenderMode::Video, "EDU config must export video");
        check(std::abs(run.processing.imu_to_camera_rotation(0, 1) + 0.004186664955558387) < 1e-12 &&
                  std::abs(run.processing.imu_to_camera_rotation(1, 0) - 0.004186616422762236) < 1e-12,
              "IMU mounting rotation was not read");

        std::ifstream input(config_path);
        auto json = nlohmann::json::parse(input);
        json["input"]["imu_json"] = "../data/gopro6_imu_reference.json";
        require_rejected(json, scratch);
        json["input"].erase("imu_json");
        json["input"].erase("imu_csv");
        require_rejected(json, scratch);
        auto bad_rotation = json;
        bad_rotation["input"]["imu_csv"] = "../data/EDU-20261224-173347/imu.csv";
        bad_rotation["imu"]["imu_to_camera_rotation"][0][0] = 2.0;
        require_rejected(bad_rotation, scratch);
        json["input"]["imu_csv"] = "../data/EDU-20261224-173347/imu.csv";
        json["input"].erase("frames_csv");
        std::ofstream(scratch) << json.dump(2);
        auto no_frames = eis::load_run_config(scratch);
        check(no_frames.frames_csv.empty(), "frames_csv must be optional");

        std::filesystem::remove(scratch);
        std::cout << "EDU config test passed\n";
        return 0;
    } catch (const std::exception &error) {
        std::filesystem::remove(scratch);
        std::cerr << error.what() << '\n';
        return 1;
    }
}
