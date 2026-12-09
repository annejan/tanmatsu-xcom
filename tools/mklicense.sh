#!/usr/bin/env bash
# SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
# SPDX-License-Identifier: MIT
#
# Writes metadata/LICENSE, the licence file that goes into the app
# repository package with the binary: the overview (LICENSE), then the full
# text of every licence in the binary. The Sustainable Use License, the GPL
# and the LGPL all ask that their text travel with the program.
#   tools/mklicense.sh

set -euo pipefail
cd "$(dirname "$0")/.."

out=metadata/LICENSE
{
    cat LICENSE
    for f in LICENSES/*.txt; do
        id=$(basename "$f" .txt)
        printf '\n\n==============================================================================\n%s\n==============================================================================\n\n' "$id"
        cat "$f"
    done
    # The LGPL version 3 builds on the GPL version 3: its text, from
    # SDL_audiolib.
    printf '\n\n==============================================================================\n%s\n==============================================================================\n\n' "GPL-3.0-or-later"
    cat components/devilutionx/3rdparty/SDL_audiolib/COPYING
} > "$out"
echo "$out: $(wc -c < "$out") bytes"
