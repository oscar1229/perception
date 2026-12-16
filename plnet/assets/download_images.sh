#!/usr/bin/env bash
# Install the two reference images under the names used by config.yaml.
set -euo pipefail
dir="$(cd "$(dirname "$0")" && pwd)"
base_url="https://archive.spacemit.com/spacemit-ai/model_zoo/assets/image"

download_image() (
    local remote="$1" target="$dir/$2" digest="$3" temp
    if [[ -f "$target" ]] && printf '%s  %s\n' "$digest" "$target" | sha256sum --check --status; then
        printf 'Already verified: %s\n' "$target"
        return
    fi
    temp="$(mktemp "$target.XXXXXX")"
    trap 'rm -f -- "$temp"' EXIT
    curl --proto '=https' --proto-redir '=https' --fail --location --retry 3 --retry-all-errors \
        --connect-timeout 15 --max-time 120 --output "$temp" "$base_url/$remote"
    printf '%s  %s\n' "$digest" "$temp" | sha256sum --check --status || {
        printf 'Checksum mismatch: %s\n' "$remote" >&2
        exit 1
    }
    mv -- "$temp" "$target"
    printf 'Installed: %s\n' "$target"
)

download_image 010_DSC_0410.jpg DSC_0410.JPG 1d6a86be44519faf4c86e9a869c5b298a5a7e1478f7479400c28aa2d018bd1b0
download_image 011_DSC_0411.jpg DSC_0411.JPG 7211ee48ec2fbc082d2dabf8dbf503c853a473712375c2ad32a29d538a168a47
