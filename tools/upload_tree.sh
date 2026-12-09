#!/usr/bin/env bash
# SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
# SPDX-License-Identifier: MIT
#
# Uploads a folder and everything in it to the badge over badgelink.
#   tools/upload_tree.sh <local folder> <folder on the badge>
# "fs mkdir" on a folder that exists makes badgelink wait for a time-out:
# look first.

set -euo pipefail

src=$(realpath "$1")
dst=$2
bl=$(realpath "$(dirname "$0")/../badgelink/tools/badgelink.sh")

mkdir_badge() {
    "$bl" fs stat "$1" > /dev/null 2>&1 || "$bl" fs mkdir "$1"
}

mkdir_badge "$dst"
cd "$src"
find . -mindepth 1 -type d | sort | while read -r d; do
    mkdir_badge "$dst/${d#./}"
done
find . -type f | sort | while read -r f; do
    echo "$dst/${f#./}"
    "$bl" fs upload "$dst/${f#./}" "$src/${f#./}"
done
