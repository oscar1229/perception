// SPDX-License-Identifier: GPL-3.0-or-later
#include "input/imu_csv.hpp"
#include <charconv>
#include <cmath>
#include <stdexcept>
#include <string>
#include <vector>

namespace eis {

namespace {

void expect(bool ok, const char *message) {
    if (!ok)
        throw std::runtime_error(std::string("IMU CSV: ") + message);
}

std::vector<std::string> split(const std::string &line) {
    std::vector<std::string> fields;
    std::string field;
    for (char ch : line) {
        if (ch == '\r')
            continue;
        if (ch == ',') {
            fields.push_back(field);
            field.clear();
        } else {
            field += ch;
        }
    }
    fields.push_back(field);
    return fields;
}

int64_t parse_i64(const std::string &text) {
    int64_t value = 0;
    const char *end = text.data() + text.size();
    auto result = std::from_chars(text.data(), end, value);
    expect(result.ec == std::errc() && result.ptr == end, "expected an integer field");
    return value;
}

double parse_double(const std::string &text) {
    size_t used = 0;
    double value = std::stod(text, &used);
    expect(used == text.size() && std::isfinite(value), "expected a finite number field");
    return value;
}

} // namespace

ImuCsvReader::ImuCsvReader(const std::filesystem::path &path, int64_t epoch_ns)
    : file_(path), epoch_ns_(epoch_ns) {
    expect(file_.good(), "cannot open file");
    std::string header;
    expect(bool(std::getline(file_, header)), "missing header");
    const auto fields = split(header);
    static const char *const expected[] = {"imu_ns",   "camera_ns", "gx_rad_s", "gy_rad_s",
                                           "gz_rad_s", "ax_m_s2",   "ay_m_s2",  "az_m_s2"};
    expect(fields.size() >= 8, "expected eight columns");
    for (size_t i = 0; i < 8; ++i)
        expect(fields[i] == expected[i], "unexpected header column");
}

std::optional<ImuSample> ImuCsvReader::read_row() {
    std::string line;
    while (std::getline(file_, line)) {
        if (line.empty() || line == "\r")
            continue;
        const auto f = split(line);
        expect(f.size() >= 8, "row needs eight columns");
        parse_i64(f[0]); // imu_ns is the raw sample stamp; camera_ns is the aligned clock.
        const int64_t camera_ns = parse_i64(f[1]);
        ImuSample sample{(double(camera_ns - epoch_ns_)) / 1e6,
                         {parse_double(f[2]), parse_double(f[3]), parse_double(f[4])},
                         {parse_double(f[5]), parse_double(f[6]), parse_double(f[7])}};
        expect(!previous_time_ || sample.time_ms > *previous_time_, "camera_ns must increase");
        previous_time_ = sample.time_ms;
        return sample;
    }
    expect(!file_.bad(), "read error");
    return {};
}

std::optional<ImuSample> ImuCsvReader::read_through(double cutoff_ms) {
    if (ended_)
        return {};
    if (!pending_) {
        pending_ = read_row();
        if (!pending_) {
            ended_ = true;
            return {};
        }
    }
    if (pending_->time_ms > cutoff_ms)
        return {};
    ImuSample sample = *pending_;
    pending_.reset();
    return sample;
}

} // namespace eis
