#!/bin/bash
# Download ALIKED extractor and its LightGlue matcher models from SpaceMIT model zoo.
# Run from anywhere; files are written next to this script.
set -euo pipefail
DIR="$(cd "$(dirname "$0")" && pwd)"
source "$DIR/../download_common.sh"
BASE_ALIKED="https://archive.spacemit.com/spacemit-ai/model_zoo/vision/aliked"

download() {
    download_model "$1" "$2"
}

# ALIKED extractor variants
# *_without_dfc: DeformConv replaced with GridSample for SpaceMIT EP compatibility.
# Use without_dfc variants on SpaceMIT EP; the plain variants require DeformConv support.
download "$BASE_ALIKED/aliked-n16rot_512x512_topk512.fp16.onnx" \
         "$DIR/aliked-n16rot_512x512_topk512.fp16.onnx"
download "$BASE_ALIKED/aliked-n16rot_512x512_topk512_without_dfc.fp16.onnx" \
         "$DIR/aliked-n16rot_512x512_topk512_without_dfc.fp16.onnx"
download "$BASE_ALIKED/aliked-t16_512x512_topk512.fp16.onnx" \
         "$DIR/aliked-t16_512x512_topk512.fp16.onnx"
download "$BASE_ALIKED/aliked-t16_512x512_topk512_without_dfc.fp16.onnx" \
         "$DIR/aliked-t16_512x512_topk512_without_dfc.fp16.onnx"

# LightGlue matcher weights for ALIKED (hosted under the aliked directory)
download "$BASE_ALIKED/lightglue_for_aliked_512_depth1.fp16.onnx" \
         "$DIR/lightglue_for_aliked_512_depth1.fp16.onnx"
download "$BASE_ALIKED/lightglue_for_aliked_512_depth9.fp16.onnx" \
         "$DIR/lightglue_for_aliked_512_depth9.fp16.onnx"

echo "done."
