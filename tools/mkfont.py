#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
# SPDX-License-Identifier: GPL-3.0-or-later
"""Write OpenXcom's Font.dat without the Japanese, Korean and Chinese glyph
sheets. The game loads every sheet that Font.dat names at start-up: those
three are 7.5 MB in memory (scout 3), more than Terror from the Deep can
spare on the badge. The English, European, Cyrillic and Greek letters stay.

    tools/mkfont.py <upstream Font.dat> <output Font.dat>
"""
import re
import sys

DROP = re.compile(r"_(jp|ko|zh-TW)\.png\s*$")


def main():
    if len(sys.argv) != 3:
        sys.exit(__doc__)
    out, skipping = [], False
    for line in open(sys.argv[1], encoding="utf-8"):
        # An image entry is "      - file: X.png" with its "chars:" lines
        # under it; it ends at the next entry or the next font.
        if re.match(r"\s*- file:", line):
            skipping = bool(DROP.search(line))
        elif re.match(r"\s*- id:", line) or re.match(r"\S", line):
            skipping = False
        if not skipping:
            out.append(line)
    text = "".join(out)
    if re.search(r"_(jp|ko|zh-TW)\.png", text):
        sys.exit("mkfont.py: a CJK sheet is left; Font.dat changed upstream")
    open(sys.argv[2], "w", encoding="utf-8").write(text)


if __name__ == "__main__":
    main()
