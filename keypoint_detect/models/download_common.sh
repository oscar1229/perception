#!/usr/bin/env bash
# Shared atomic installation and transport recovery for the model download scripts.
MODEL_CHECKSUMS="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)/checksums.sha256"

download_model() (
    set -euo pipefail
    local source="$1" dst="$2" checksum="${3:-}"
    if [[ -z "$checksum" ]]; then
        if [[ "$source" != https://* && -f "$source" ]]; then
            checksum="$(sha256sum -- "$source")"
            checksum="${checksum%% *}"
        else
            checksum="$(awk -v name="$(basename "$dst")" '$2 == name { print $1 }' "$MODEL_CHECKSUMS")"
        fi
    fi
    if [[ ! "$checksum" =~ ^[0-9a-f]{64}$ ]]; then
        printf 'Missing reference checksum: %s\n' "$dst" >&2
        exit 1
    fi
    if [[ -f "$dst" ]] && printf '%s  %s\n' "$checksum" "$dst" | sha256sum --check --status; then
        printf 'Already verified: %s\n' "$dst"
        exit 0
    fi

    local tmp
    tmp="$(mktemp "$dst.XXXXXX")"
    trap 'rm -f -- "$tmp"' EXIT
    if [[ "$source" == https://* ]]; then
        if ! curl --proto '=https' --proto-redir '=https' -fL --progress-bar \
            --retry 5 --retry-all-errors --retry-delay 2 --connect-timeout 15 \
            --max-time 600 --speed-limit 1024 --speed-time 30 -o "$tmp" -- "$source"; then
            printf 'Download failed: %s\n' "$source" >&2
            exit 1
        fi
    else
        cp -- "$source" "$tmp" || exit 1
    fi
    if ! printf '%s  %s\n' "$checksum" "$tmp" | sha256sum --check --status; then
        printf 'Model checksum mismatch: %s\n' "$dst" >&2
        exit 1
    fi
    mv -- "$tmp" "$dst" || exit 1
    printf 'Installed: %s\n' "$dst"
)
