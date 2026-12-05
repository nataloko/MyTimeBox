#!/bin/bash
# Fetch the pinned third party code for the band monitor firmware into deps/.
# Each one is a shallow fetch of one exact commit (see tools/UPSTREAM.md).
# Runs on the host or in the divoom-fw container (needs only git).
set -euo pipefail
HERE="$(cd "$(dirname "$0")" && pwd)"
DEPS="$HERE/deps"

fetch() {   # fetch <folder> <url> <commit>
    local dir="$DEPS/$1" url="$2" sha="$3" got
    if [ -d "$dir/.git" ] && [ "$(git -C "$dir" rev-parse HEAD)" = "$sha" ]; then
        echo "$1: already at $sha"
        return
    fi
    rm -rf "$dir"
    mkdir -p "$dir"
    git -C "$dir" init -q
    git -C "$dir" remote add origin "$url"
    git -C "$dir" fetch -q --depth 1 origin "$sha"
    git -C "$dir" checkout -q FETCH_HEAD
    got="$(git -C "$dir" rev-parse HEAD)"
    if [ "$got" != "$sha" ]; then
        echo "$1: got $got, wanted $sha" >&2
        exit 1
    fi
    echo "$1: $got"
}

fetch tinyusb https://github.com/hathach/tinyusb.git 86ad6e56c1700e85f1c5678607a762cfe3aa2f47
fetch nrfx https://github.com/NordicSemiconductor/nrfx.git 7c47cc0a56ce44658e6da2458e86cd8783ccc4a2
fetch CMSIS_5 https://github.com/ARM-software/CMSIS_5.git 2b7495b8535bdcb306dac29b9ded4cfb679d7e5c
