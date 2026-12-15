#ifndef SLIM_OUTPUT_H
#define SLIM_OUTPUT_H

#include <cstdint>
#include <vector>

#include <onnxruntime_cxx_api.h>

namespace slim_detail {
const float* float_matrix_output(const std::vector<Ort::Value>& outputs, const char* stage,
                                int64_t rows, int64_t cols);
}  // namespace slim_detail

#endif  // SLIM_OUTPUT_H
