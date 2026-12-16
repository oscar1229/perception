// Options of plnet_demo, read from cpp/config.yaml and the command line.
#ifndef OPTIONS_H
#define OPTIONS_H

#include <string>

#include "plnet/plnet.h"

extern const std::string kCppDir;         // absolute path of cpp/, set by CMake
extern const std::string kDefaultConfig;  // <cpp>/config.yaml

struct Args {
    std::string mode = "match";  // detect | match
    std::string image0 = kCppDir + "/assets/DSC_0410.JPG";
    std::string image1 = kCppDir + "/assets/DSC_0411.JPG";
    std::string output_dir = ".";
    float line_threshold = 0.75f;  // AirSLAM plnet.line_threshold
    float line_length = 50.f;      // AirSLAM plnet.line_length_threshold, model-input pixels
    float mnn_threshold = 0.7f;    // minimum descriptor similarity for a point match
    float ransac_px = 4.f;         // MAGSAC++ threshold, original pixels
    int warmup = 1;                // untimed runs per image before timing (first run initializes the EP)
    int runs = 1;                  // timed runs per image
    bool dump = false;             // write raw detections as text
    PLNetConfig config;
};

void print_usage(const char* prog);

// Throws std::invalid_argument / std::runtime_error on bad input.
Args parse_args(int argc, char** argv);

#endif  // OPTIONS_H
