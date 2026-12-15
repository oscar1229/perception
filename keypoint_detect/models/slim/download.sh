#!/usr/bin/env bash
# Download the SLiM ONNX models from the SpaceMIT model archive, or install a local export.
set -euo pipefail
DIR="$(cd "$(dirname "$0")" && pwd)"
source "$DIR/../download_common.sh"
BASE_URL="https://archive.spacemit.com/spacemit-ai/model_zoo/vision/slim"
SOURCE="${1:-}"
if [[ $# -gt 1 ]]; then
    printf 'Usage: %s [local-slim-model-directory]\n' "$0" >&2
    exit 2
fi

models=(
    slim_frame_encoder_640x640.fp16.onnx
    slim_pair_backbone_640x640.fp16.onnx
    slim_coarse_640x640_k512.fp16.onnx
    slim_refine_640x640.fp16.onnx
)
status=0
for model in "${models[@]}"; do
    dst="$DIR/$model"
    if [[ -n "$SOURCE" ]]; then
        source_model="$SOURCE/$model"
    else
        source_model="$BASE_URL/$model"
    fi
    if ! download_model "$source_model" "$dst"; then
        status=1
    fi
done
exit "$status"
