/**
 * @file config.cpp
 * @brief YAML config loading (yaml-cpp).
 */

#include "config.h"

#include <stdexcept>
#include <vector>

#include <yaml-cpp/yaml.h>

namespace {

YAML::Node load_yaml(const std::string& path) {
    try {
        return YAML::LoadFile(path);
    } catch (const YAML::Exception& e) {
        throw std::runtime_error("Could not load config " + path + ": " + e.what());
    }
}

/// Read a required scalar; YAML null counts as missing.
template <typename T>
T get(const YAML::Node& section, const std::string& section_name, const std::string& key) {
    const YAML::Node node = section[key];
    if (!node || node.IsNull()) {
        throw std::runtime_error("config: missing '" + section_name + "." + key + "'");
    }
    try {
        return node.as<T>();
    } catch (const YAML::Exception& e) {
        throw std::runtime_error("config: invalid '" + section_name + "." + key + "': " + e.what());
    }
}

/// Read an optional number; absent or YAML null -> std::nullopt.
std::optional<double> get_optional(const YAML::Node& section, const std::string& section_name,
                                    const std::string& key) {
    const YAML::Node node = section[key];
    if (!node || node.IsNull()) return std::nullopt;
    return get<double>(section, section_name, key);
}

std::map<std::string, std::string> get_string_map(const YAML::Node& section,
                                                    const std::string& section_name,
                                                    const std::string& key) {
    const YAML::Node node = section[key];
    if (!node || !node.IsMap()) {
        throw std::runtime_error("config: '" + section_name + "." + key + "' must be a mapping");
    }
    std::map<std::string, std::string> result;
    for (const auto& item : node) {
        result.emplace(item.first.as<std::string>(), item.second.as<std::string>());
    }
    return result;
}

}  // namespace

Config load_config(const std::string& config_path) {
    const YAML::Node root = load_yaml(config_path);

    const char* const required[] = {"io", "pipeline", "runtime", "homography"};
    for (const char* section : required) {
        if (!root[section] || !root[section].IsMap()) {
            throw std::runtime_error(config_path + ": missing config section [" + section + "]");
        }
    }
    const YAML::Node pipeline = root["pipeline"];
    const std::string extractor_name = get<std::string>(pipeline, "pipeline", "extractor");
    const std::string matcher_name = get<std::string>(pipeline, "pipeline", "matcher");
    if (matcher_name == "slim" && extractor_name != "none") {
        throw std::invalid_argument("pipeline.matcher: slim requires pipeline.extractor: none");
    }
    if (extractor_name == "none" && matcher_name != "slim") {
        throw std::invalid_argument("pipeline.extractor: none requires pipeline.matcher: slim");
    }
    auto require_section = [&](const std::string& name) {
        if (!root[name] || !root[name].IsMap()) {
            throw std::runtime_error(config_path + ": missing config section [" + name + "]");
        }
    };
    if (extractor_name == "superpoint" || extractor_name == "aliked" || extractor_name == "traqpoint")
        require_section(extractor_name);
    if (matcher_name == "lightglue" || matcher_name == "mnn" ||
        matcher_name == "dual_softmax" || matcher_name == "slim")
        require_section(matcher_name);
    const YAML::Node io = root["io"];
    const YAML::Node runtime = root["runtime"];
    const YAML::Node superpoint = root["superpoint"];
    const YAML::Node aliked = root["aliked"];
    const YAML::Node homography = root["homography"];

    Config cfg;
    cfg.pipeline = {extractor_name, matcher_name};
    cfg.io = {get<std::string>(io, "io", "left_image"), get<std::string>(io, "io", "right_image"),
                get<std::string>(io, "io", "output_dir")};
    cfg.runtime = {get<std::string>(runtime, "runtime", "provider"),
                    get<int>(runtime, "runtime", "num_threads")};
    cfg.superpoint = {"", 0, 4, 4};
    cfg.aliked = {""};
    cfg.traqpoint = {"", 0};
    cfg.lightglue = {{}, 0.0};
    cfg.mnn = {std::nullopt, std::nullopt};
    cfg.dual_softmax = {0.01, 20.0};
    if (extractor_name == "superpoint") {
        cfg.superpoint = {get<std::string>(superpoint, "superpoint", "model"),
                            get<int>(superpoint, "superpoint", "num_keypoints"),
                            get<int>(superpoint, "superpoint", "nms_radius"),
                            get<int>(superpoint, "superpoint", "remove_borders")};
    } else if (extractor_name == "aliked") {
        cfg.aliked = {get<std::string>(aliked, "aliked", "model")};
    } else if (extractor_name == "traqpoint") {
        const YAML::Node traqpoint = root["traqpoint"];
        cfg.traqpoint = {get<std::string>(traqpoint, "traqpoint", "model"),
                        get<int>(traqpoint, "traqpoint", "num_keypoints")};
    }
    if (matcher_name == "lightglue") {
        cfg.lightglue = {get_string_map(root["lightglue"], "lightglue", "models"),
                        get<double>(root["lightglue"], "lightglue", "filter_threshold")};
    } else if (matcher_name == "mnn") {
        cfg.mnn = {get_optional(root["mnn"], "mnn", "min_similarity"),
                    get_optional(root["mnn"], "mnn", "ratio_thresh")};
    } else if (matcher_name == "dual_softmax") {
        const YAML::Node dual_softmax = root["dual_softmax"];
        cfg.dual_softmax = {get<double>(dual_softmax, "dual_softmax", "filter_threshold"),
                            get<double>(dual_softmax, "dual_softmax", "inv_temperature")};
    } else if (matcher_name == "slim") {
        const YAML::Node slim = root["slim"];
        cfg.slim.frame_encoder_model = get<std::string>(slim, "slim", "frame_encoder_model");
        cfg.slim.pair_backbone_model = get<std::string>(slim, "slim", "pair_backbone_model");
        cfg.slim.coarse_model = get<std::string>(slim, "slim", "coarse_model");
        cfg.slim.max_coarse_matches = get<int>(slim, "slim", "max_coarse_matches");
        cfg.slim.max_fine_matches = get<int>(slim, "slim", "max_fine_matches");
        cfg.slim.fine_temperature = get<float>(slim, "slim", "fine_temperature");
        cfg.slim.coarse_threshold = get<float>(slim, "slim", "coarse_threshold");
        cfg.slim.fine_threshold = get<float>(slim, "slim", "fine_threshold");
        cfg.slim.refine = get<bool>(slim, "slim", "refine");
        if (cfg.slim.refine) {
            cfg.slim.refine_model = get<std::string>(slim, "slim", "refine_model");
            cfg.slim.refine_batch_size = get<int>(slim, "slim", "refine_batch_size");
        }
    }
    cfg.homography = {get<double>(homography, "homography", "reproj_thresh"),
                        get<double>(homography, "homography", "confidence"),
                        get<int>(homography, "homography", "max_iters")};
    return cfg;
}
