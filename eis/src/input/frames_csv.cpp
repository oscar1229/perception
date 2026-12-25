// SPDX-License-Identifier: GPL-3.0-or-later
#include "input/frames_csv.hpp"
#include <charconv>
#include <cmath>
#include <stdexcept>
#include <string>
#include <vector>

namespace eis {

namespace {

void expect(bool ok, const char *message) {
    if (!ok)
        throw std::runtime_error(std::string("frames CSV: ") + message);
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

FrameCsvReader::FrameCsvReader(const std::filesystem::path &path) : file_(path) {
    expect(file_.good(), "cannot open file");
    std::string header;
    expect(bool(std::getline(file_, header)), "missing header");
    const auto fields = split(header);
    expect(fields.size() >= 3 && fields[0] == "frame" && fields[1] == "exposure_ns" &&
               fields[2] == "pts_us",
           "expected header frame,exposure_ns,pts_us");
    pending_ = read_row();
    expect(pending_.has_value(), "file has no frames");
    first_exposure_ns_ = pending_->exposure_ns;
}

std::optional<FrameStamp> FrameCsvReader::read_row() {
    std::string line;
    while (std::getline(file_, line)) {
        if (line.empty() || line == "\r")
            continue;
        const auto fields = split(line);
        expect(fields.size() >= 3, "row needs at least three columns");
        FrameStamp stamp{parse_i64(fields[0]), parse_i64(fields[1]), parse_double(fields[2]) / 1000.0};
        if (previous_frame_) {
            expect(stamp.frame == *previous_frame_ + 1, "frame numbers must be consecutive");
            expect(stamp.exposure_ns > *previous_exposure_, "exposure_ns must increase");
        }
        previous_frame_ = stamp.frame;
        previous_exposure_ = stamp.exposure_ns;
        return stamp;
    }
    expect(!file_.bad(), "read error");
    return {};
}

std::optional<FrameStamp> FrameCsvReader::next() {
    if (!pending_)
        return {};
    FrameStamp out = *pending_;
    pending_ = read_row();
    return out;
}

} // namespace eis
