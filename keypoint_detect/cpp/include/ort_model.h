/**
 * @file ort_model.h
 * @brief Thin ONNX Runtime session wrapper shared by extractors and matchers.
 *
 * Mirrors the Python load_model(model_path, provider, num_threads):
 * one InferenceSession with intra_op_num_threads set from the config.
 */

#ifndef ORT_MODEL_H
#define ORT_MODEL_H

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include <onnxruntime_cxx_api.h>

class OrtModel {
public:
    /// Load the model; serial sessions can opt into a shared SpaceMIT EP pool.
    void load(const std::string& model_path,
                const std::string& provider = "CPUExecutionProvider",
                int num_threads = 0, bool share_ep_threads = false);

    bool loaded() const { return session_ != nullptr; }

    const std::vector<std::string>& input_names() const { return input_names_; }
    const std::vector<std::string>& output_names() const { return output_names_; }

    /// Static input shape; dynamic dims are reported as -1.
    std::vector<int64_t> input_shape(size_t index) const;

    /// Run with inputs in the order of input_names(); returns all outputs.
    std::vector<Ort::Value> run(std::vector<Ort::Value>& inputs) const;

    /// Wrap a typed buffer as an input tensor (the buffer must outlive run()).
    template <typename T>
    static Ort::Value make_tensor(const T* data, const std::vector<int64_t>& shape) {
        size_t count = 1;
        for (const int64_t dim : shape) count *= static_cast<size_t>(dim);
        const auto memory = Ort::MemoryInfo::CreateCpu(OrtArenaAllocator, OrtMemTypeDefault);
        // ORT's C API accepts mutable pointers but does not write input buffers.
        return Ort::Value::CreateTensor<T>(memory, const_cast<T*>(data), count,
                                            shape.data(), shape.size());
    }

private:
    std::unique_ptr<Ort::Session> session_;
    std::vector<std::string> input_names_;
    std::vector<std::string> output_names_;
    mutable std::vector<const char*> input_name_ptrs_;
    mutable std::vector<const char*> output_name_ptrs_;
};

#endif  // ORT_MODEL_H
