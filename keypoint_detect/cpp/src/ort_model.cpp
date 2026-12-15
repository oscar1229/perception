/**
 * @file ort_model.cpp
 * @brief ONNX Runtime session wrapper implementation.
 */

#include "ort_model.h"

#include <stdexcept>
#include <unordered_map>

#ifdef HAVE_SPACEMIT_EP
#include "spacemit_ort_env.h"
#endif

namespace {

/// One process-wide ORT environment shared by every session.
Ort::Env& ort_env() {
    static Ort::Env env(ORT_LOGGING_LEVEL_WARNING, "lightglue_demo");
    return env;
}

}  // namespace

void OrtModel::load(const std::string& model_path, const std::string& provider,
                    int num_threads, [[maybe_unused]] bool share_ep_threads) {
    Ort::SessionOptions options;
    options.SetGraphOptimizationLevel(GraphOptimizationLevel::ORT_ENABLE_ALL);

    if (provider == "SpaceMITExecutionProvider") {
#ifdef HAVE_SPACEMIT_EP
        // SpaceMIT EP for RISC-V acceleration
        options.SetIntraOpNumThreads(1);
        options.SetInterOpNumThreads(1);

        std::unordered_map<std::string, std::string> ep_opts;
        ep_opts["SPACEMIT_EP_INTRA_THREAD_NUM"] = std::to_string(num_threads);
        if (share_ep_threads) ep_opts["SPACEMIT_EP_USE_GLOBAL_INTRA_THREAD"] = "1";

        Ort::Status st = Ort::SessionOptionsSpaceMITEnvInit(options, ep_opts);
        if (!st.IsOK()) {
            throw std::runtime_error("SpaceMIT EP init failed: " + std::string(st.GetErrorMessage()));
        }
#else
        throw std::runtime_error("SpaceMIT EP requested but this build has no libspacemit_ep");
#endif
    } else if (provider == "CPUExecutionProvider") {
        options.SetIntraOpNumThreads(num_threads);
    } else {
        throw std::invalid_argument("Unsupported provider '" + provider +
                                    "', expected CPUExecutionProvider or SpaceMITExecutionProvider");
    }

    session_ = std::make_unique<Ort::Session>(ort_env(), model_path.c_str(), options);

    Ort::AllocatorWithDefaultOptions allocator;
    input_names_.clear();
    output_names_.clear();
    for (size_t i = 0; i < session_->GetInputCount(); ++i) {
        input_names_.emplace_back(session_->GetInputNameAllocated(i, allocator).get());
    }
    for (size_t i = 0; i < session_->GetOutputCount(); ++i) {
        output_names_.emplace_back(session_->GetOutputNameAllocated(i, allocator).get());
    }

    // Cache name pointers to avoid rebuilding arrays on every run
    input_name_ptrs_.clear();
    output_name_ptrs_.clear();
    for (const auto& name : input_names_) {
        input_name_ptrs_.push_back(name.c_str());
    }
    for (const auto& name : output_names_) {
        output_name_ptrs_.push_back(name.c_str());
    }
}

std::vector<int64_t> OrtModel::input_shape(size_t index) const {
    if (!session_) {
        throw std::runtime_error("load_model() must be called before reading input shapes");
    }
    return session_->GetInputTypeInfo(index).GetTensorTypeAndShapeInfo().GetShape();
}

std::vector<Ort::Value> OrtModel::run(std::vector<Ort::Value>& inputs) const {
    if (!session_) {
        throw std::runtime_error("load_model() must be called before inference()");
    }
    if (inputs.size() != input_names_.size()) {
        throw std::invalid_argument("Model expects " + std::to_string(input_names_.size()) +
                                    " inputs, got " + std::to_string(inputs.size()));
    }
    return session_->Run(Ort::RunOptions{nullptr}, input_name_ptrs_.data(), inputs.data(),
                        inputs.size(), output_name_ptrs_.data(), output_name_ptrs_.size());
}
