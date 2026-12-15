#!/usr/bin/env bash
# Download the TraqPoint ONNX model from the SpaceMIT model archive.
set -euo pipefail
DIR="$(cd "$(dirname "$0")" && pwd)"
source "$DIR/../download_common.sh"
MODEL=traqpoint_320x448.fp16.onnx
DST="$DIR/$MODEL"
URL="https://archive.spacemit.com/spacemit-ai/model_zoo/vision/traqpoint/$MODEL"
SOURCE="${1:-$URL}"

if [[ $# -gt 1 ]]; then
    printf 'Usage: %s [local-model-path-or-https-url]\n' "$0" >&2
    exit 2
fi
download_model "$SOURCE" "$DST" 1de1a9ba8f35b6c348f1531ca4eb318fb511ff21635e4af73d9f8f68bdc86fdf
