#!/usr/bin/env bash
set -euo pipefail

cd -- "$(dirname -- "${BASH_SOURCE[0]}")"
base_url='https://archive.spacemit.com/spacemit-ai/model_zoo/eis'

verify() {
    printf '%s  %s\n' "$1" "$2" | sha256sum --check --status
}

download_file() {
    local file="$1" url="$2" sha256="$3"
    if [[ -e "$file" ]]; then
        if verify "$sha256" "$file"; then
            echo "Already verified: $PWD/$file"
            return 0
        fi
        echo "Checksum mismatch. Move the existing file aside and retry: $PWD/$file" >&2
        return 1
    fi

    local partial="$file.part"
    if [[ -L "$file" || -L "$partial" ]]; then
        echo "Check the destination paths before retrying: $PWD/$file" >&2
        return 1
    fi

    if [[ -f "$partial" ]] && ! verify "$sha256" "$partial"; then
        rm -f -- "$partial"
    fi
    if [[ ! -f "$partial" ]]; then
        mkdir -p -- "$(dirname -- "$file")"
        curl --fail --location --retry 3 --connect-timeout 15 \
            --speed-limit 1024 --speed-time 30 --continue-at - \
            --progress-bar --output "$partial" "$url"
        if ! verify "$sha256" "$partial"; then
            echo "SHA-256 mismatch. Move $partial aside and retry." >&2
            return 1
        fi
    fi

    mv -- "$partial" "$file"
    echo "Saved: $PWD/$file"
}

exec 9< .
flock -n 9 || { echo "A download is already running in $PWD" >&2; exit 1; }

case "${1:-gopro}" in
    gopro)
        download_file 'GoPro Hero 6.MP4' \
            "$base_url/GoPro%20Hero%206.MP4" \
            '7c73e5bff9677d929eb8ffa85de0e7f882050f03d0f71808d4cff12ea9f956c2'
        ;;
    go2-edu)
        download_file 'go2-edu/frames.csv' \
            "$base_url/go2-edu/frames.csv" \
            'd2a894448c47d7f73e7bd1d4baa9d1b0c453bdf1b2476ebaeb26cc8ece835603'
        download_file 'go2-edu/imu.csv' \
            "$base_url/go2-edu/imu.csv" \
            '08251b005b8f4f2ae293dd2571460d219f68e43dcd6c5609c1d56af7419398ee'
        download_file 'go2-edu/raw.mp4' \
            "$base_url/go2-edu/raw.mp4" \
            '10498c739c24781dc58dce6ca7510f0c77425493db0627b6e19c294d0d9114c1'
        ;;
    *)
        echo "Usage: $0 [gopro|go2-edu]" >&2
        exit 2
        ;;
esac
