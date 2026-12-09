#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
# SPDX-License-Identifier: GPL-3.0-or-later
"""Put each sample of one task in a bucket by the first matching name on its
backtrace, per 5-second window: where did the start-up go, over time.

    tools/profile_buckets.py profile.bin application.elf [game|loader] [step-seconds]
"""
import collections
import struct
import sys

sys.path.insert(0, __file__.rsplit("/", 1)[0])
from profile_report import resolve  # noqa: E402

BUCKETS = [
    ("sd:stat", ("f_stat",)), ("sd:open", ("f_open",)), ("sd:dir", ("f_readdir", "f_opendir")),
    ("sd:read", ("f_read",)), ("sd:other", ("sdmmc_",)),
    ("yaml", ("YAML::",)), ("pck/spk", ("SurfaceSet::", "Surface::load")), ("opl", ("OPL", "AdlibMusic")),
    ("sound", ("SoundSet", "Mix_", "load_wav")), ("malloc", ("multi_heap", "heap_caps", "operator new")),
    ("mod", ("OpenXcom::Mod", "OpenXcom::Rule", "FileMap")),
]


def main():
    data = open(sys.argv[1], "rb").read()
    which = {"game": 0, "loader": 1}[sys.argv[3] if len(sys.argv) > 3 else "loader"]
    step = float(sys.argv[4]) if len(sys.argv) > 4 else 5.0
    raw = [struct.unpack_from("<24I", data, i) for i in range(0, len(data) - 95, 96)]
    raw = [s for s in raw if (s[2] >> 16) & 0xFF == which]
    names = resolve(sys.argv[2], [a for s in raw for a in (s[0], s[1]) + s[4:] if a])
    rows = collections.defaultdict(collections.Counter)
    total = collections.Counter()
    for s in raw:
        chain = [names[a] for a in (s[0], s[1]) + s[4:] if a]
        bucket = "cpu:other" if s[2] & 0xFF != 2 else "wait:other"
        for name, keys in BUCKETS:
            if any(k in c for c in chain for k in keys):
                bucket = name
                break
        if s[2] & 0xFF == 2 and not bucket.startswith(("sd", "wait")):
            bucket = "wait:" + bucket
        window = int(s[3] / 100.0 // step * step)
        rows[window][bucket] += 1
        total[bucket] += 1
    order = [b for b, _ in total.most_common()]
    print("%6s " % "s" + " ".join("%10s" % b[:10] for b in order))
    for w in sorted(rows):
        print("%6d " % w + " ".join("%10d" % rows[w][b] for b in order))
    print("%6s " % "all" + " ".join("%10d" % total[b] for b in order))


if __name__ == "__main__":
    main()
