// Demo options: built-in defaults < YAML config (cpp/config.yaml unless --config)
// < command line (--key value, `-` or `_` both accepted). Relative paths in the
// config are resolved against the config file's directory.
#include "options.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdlib>
#include <filesystem>  // NOLINT(build/c++17)
#include <fstream>
#include <iostream>
#include <map>
#include <stdexcept>

namespace fs = std::filesystem;
using Options = std::map<std::string, std::string>;

const std::string kCppDir = PLNET_CPP_DIR;
const std::string kDefaultConfig = kCppDir + "/config.yaml";

namespace {

std::string trim(const std::string& s) {
    const size_t begin = s.find_first_not_of(" \t\r\n");
    if (begin == std::string::npos) return "";
    return s.substr(begin, s.find_last_not_of(" \t\r\n") - begin + 1);
}

// One spelling per option, so that a config key and a command-line flag for the
// same option (output_dir / --output-dir, s0 / stage0_path) collide in the map.
std::string canonical_key(std::string key) {
    std::replace(key.begin(), key.end(), '-', '_');
    if (key == "s0") return "stage0_path";
    if (key == "s1") return "stage1_path";
    if (key == "threads") return "num_threads";
    return key;
}

bool is_path_key(const std::string& key) {
    return key == "image0" || key == "image1" || key == "output_dir" || key == "stage0_path" ||
            key == "stage1_path";
}

// Minimal YAML parser: one `key: value` per line. Handles full-line and trailing
// `# comments`, quoted values and CRLF line endings; no nesting or lists.
Options parse_yaml(const std::string& path) {
    std::ifstream in(path);
    if (!in) throw std::runtime_error("cannot read config " + path);
    Options kv;
    std::string line;
    for (int line_no = 1; std::getline(in, line); ++line_no) {
        // As in YAML, '#' starts a comment at line start or after whitespace.
        for (size_t i = 0; i < line.size(); ++i) {
            if (line[i] == '#' && (i == 0 || std::isspace((unsigned char)line[i - 1]))) {
                line.resize(i);
                break;
            }
        }
        line = trim(line);
        if (line.empty()) continue;
        const size_t colon = line.find(':');
        const std::string key = colon == std::string::npos ? "" : trim(line.substr(0, colon));
        if (key.empty()) {
            throw std::runtime_error(path + ":" + std::to_string(line_no) + ": expected 'key: value'");
        }
        std::string value = trim(line.substr(colon + 1));
        if (value.size() >= 2 && (value.front() == '"' || value.front() == '\'') &&
                value.back() == value.front()) {
            value = value.substr(1, value.size() - 2);
        }
        if (!value.empty()) kv[canonical_key(key)] = value;  // `key:` alone keeps the default
    }
    return kv;
}

// Relative paths in a config are resolved against the file's own directory, so
// the config works no matter where the program is started from.
Options load_config(const std::string& path) {
    Options kv = parse_yaml(path);
    const fs::path base = fs::absolute(path).parent_path();
    for (auto& [key, value] : kv) {
        if (is_path_key(key) && fs::path(value).is_relative()) {
            value = (base / value).lexically_normal().string();
        }
    }
    return kv;
}

double to_number(const std::string& key, const std::string& value) {
    size_t used = 0;
    double number = 0;
    try {
        number = std::stod(value, &used);
    } catch (const std::exception&) {
        used = 0;
    }
    if (used == 0 || used != value.size()) {
        throw std::invalid_argument("invalid number for " + key + ": '" + value + "'");
    }
    return number;
}

int to_int(const std::string& key, const std::string& value) {
    const double number = to_number(key, value);
    if (number != std::floor(number)) {
        throw std::invalid_argument("expected an integer for " + key + ": '" + value + "'");
    }
    return (int)number;
}

bool to_bool(const std::string& key, std::string value) {
    std::transform(value.begin(), value.end(), value.begin(), ::tolower);
    if (value == "true" || value == "yes" || value == "on" || value == "1") return true;
    if (value == "false" || value == "no" || value == "off" || value == "0") return false;
    throw std::invalid_argument("expected true/false for " + key + ": '" + value + "'");
}

}  // namespace

void print_usage(const char* prog) {
    std::cout << "usage: " << prog << " [--config YAML] [--key value ...]\n"
                        << "  default config: " << kDefaultConfig << "\n"
                        << "  keys: mode (detect|match), image0, image1, output_dir, s0, s1,\n"
                "        provider (auto|cpu|spacemit), threads, affinity,\n"
                "        keypoint_threshold, max_keypoints, nms_mode (greedy|maxpool),\n"
                "        line_threshold, line_length,\n"
                "        mnn_threshold, ransac_px, warmup, runs, dump (true|false)\n";
}

namespace {

void apply_option(Args& args, const std::string& key, const std::string& value) {
    if (key == "mode") args.mode = value;
    else if (key == "image0") args.image0 = value;
    else if (key == "image1") args.image1 = value;
    else if (key == "output_dir") args.output_dir = value;
    else if (key == "stage0_path") args.config.stage0_path = value;
    else if (key == "stage1_path") args.config.stage1_path = value;
    else if (key == "keypoint_threshold") args.config.keypoint_threshold = (float)to_number(key, value);
    else if (key == "max_keypoints") args.config.max_keypoints = to_int(key, value);
    else if (key == "nms_mode") args.config.nms_mode = value;
    else if (key == "line_threshold") args.line_threshold = (float)to_number(key, value);
    else if (key == "line_length") args.line_length = (float)to_number(key, value);
    else if (key == "mnn_threshold") args.mnn_threshold = (float)to_number(key, value);
    else if (key == "ransac_px") args.ransac_px = (float)to_number(key, value);
    else if (key == "provider") args.config.provider = value;
    else if (key == "num_threads") args.config.num_threads = to_int(key, value);
    else if (key == "affinity") args.config.affinity = value;
    else if (key == "warmup") args.warmup = to_int(key, value);
    else if (key == "runs") args.runs = to_int(key, value);
    else if (key == "dump") args.dump = to_bool(key, value);
    else throw std::invalid_argument("unknown option: " + key);
}

}  // namespace

Args parse_args(int argc, char** argv) {
    std::string config_path;
    Options cli;
    for (int i = 1; i < argc; ++i) {
        const std::string key = argv[i];
        if (key == "-h" || key == "--help") {
            print_usage(argv[0]);
            std::exit(0);
        }
        if (key.rfind("--", 0) != 0 || i + 1 >= argc) {
            throw std::invalid_argument("bad argument: " + key);
        }
        if (key == "--config") config_path = argv[++i];
        else cli[canonical_key(key.substr(2))] = argv[++i];
    }
    if (config_path.empty() && fs::is_regular_file(kDefaultConfig)) config_path = kDefaultConfig;

    Options kv;
    if (!config_path.empty()) {
        kv = load_config(config_path);
        std::cout << "config: " << fs::absolute(config_path).lexically_normal().string() << "\n";
    } else {
        std::cout << "config: none (built-in defaults)\n";
    }
    for (const auto& [key, value] : cli) kv[key] = value;

    Args args;
    args.config.stage0_path = kCppDir + "/models/plnet_s0_320x448.onnx";
    args.config.stage1_path = kCppDir + "/models/plnet_s1_320x448.onnx";
    args.config.keypoint_threshold = 0.004f;  // AirSLAM plnet.keypoint_threshold
    args.config.max_keypoints = 1000;
    for (const auto& [key, value] : kv) apply_option(args, key, value);

    if (args.mode != "detect" && args.mode != "match") {
        throw std::invalid_argument("mode must be detect or match, got '" + args.mode + "'");
    }
    if (args.config.num_threads < 1) throw std::invalid_argument("num_threads must be >= 1");
    if (args.config.nms_mode != "maxpool" && args.config.nms_mode != "greedy") {
        throw std::invalid_argument("nms_mode must be maxpool or greedy, got '" +
                                args.config.nms_mode + "'");
    }
    if (args.warmup < 0) throw std::invalid_argument("warmup must be >= 0");
    if (args.runs < 1) throw std::invalid_argument("runs must be >= 1");
    return args;
}
