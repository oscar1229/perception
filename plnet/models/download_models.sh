#!/bin/bash
# 下载 plnet demo 用到的三个 ONNX 模型到本脚本所在目录。
# 已存在且大小一致的文件跳过；传 -f 强制重新下载。
set -euo pipefail

base="https://archive.spacemit.com/spacemit-ai/model_zoo/vision/plnet"
models=(
  plnet_s0_320x448.fp16.onnx
  plnet_s0_320x448.q.onnx
  plnet_s1_320x448.fp16.onnx
)
dir=$(cd "$(dirname "$0")" && pwd)

force=0
[ "${1:-}" = "-f" ] && force=1

for name in "${models[@]}"; do
  dest="$dir/$name"
  size=$(curl -fsSL -o /dev/null -w '%header{content-length}' "$base/$name")
  if [ "$force" = 0 ] && [ -f "$dest" ] && [ "$(stat -c %s "$dest")" = "$size" ]; then
    echo "skip $name (已存在, $size 字节)"
    continue
  fi
  echo "download $name ($size 字节)"
  curl -fL --retry 3 -o "$dest.part" "$base/$name"
  mv "$dest.part" "$dest"
done
echo "完成: $dir"
