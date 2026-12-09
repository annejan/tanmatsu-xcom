#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
# SPDX-License-Identifier: GPL-3.0-or-later
"""Report on a profile from the badge (see components/openxcom/port/profiler.c).

    tools/profile_report.py profile.bin build/tanmatsu/application.elf [task] [from-to]

task: game (default), loader or all. from-to: seconds since boot, e.g. 5-60.
Each sample is where a task was at one tick: its program counter, its return
address and its state. Samples taken while it waited (blocked) are reported
apart, by the function that waited.
"""
import collections
import glob
import os
import struct
import subprocess
import sys

STATES = {0: "running", 1: "ready", 2: "blocked", 3: "suspended", 4: "deleted"}


def addr2line_tool():
    found = sorted(glob.glob(os.path.expanduser(
        "~/.espressif/tools/**/riscv32-esp-elf-addr2line"), recursive=True))
    if not found:
        sys.exit("riscv32-esp-elf-addr2line not found")
    return found[-1]


def resolve(elf, addresses):
    addresses = sorted(set(addresses))
    out = subprocess.run([addr2line_tool(), "-f", "-C", "-e", elf] + ["0x%x" % a for a in addresses],
                         capture_output=True, text=True, check=True).stdout.splitlines()
    names = {}
    for i, address in enumerate(addresses):
        function = out[2 * i]
        where = os.path.basename(out[2 * i + 1].split(" ")[0])
        names[address] = "%s (%s)" % (function, where)
    return names


TASKS = {"game": 0, "loader": 1}


def main():
    if len(sys.argv) not in (3, 4, 5):
        sys.exit(__doc__)
    data = open(sys.argv[1], "rb").read()
    size = 96  # pc, ra, state, tick, STACK_CODE 20 in port/profiler.c
    raw = [struct.unpack_from("<24I", data, i) for i in range(0, len(data) - size + 1, size)]
    which = sys.argv[3] if len(sys.argv) > 3 else "game"
    low, high = 0.0, 1e9
    if len(sys.argv) > 4:
        low, high = (float(x) for x in sys.argv[4].split("-"))
    # Ticks are 10 ms. The state word carries the slot in bits 16-23.
    samples = [(s[0], s[1], s[2] & 0xFF) + s[4:] for s in raw
               if (which == "all" or (s[2] >> 16) & 0xFF == TASKS[which]) and low <= s[3] / 100.0 < high]
    if raw:
        print("Ticks %.1f to %.1f s; task %s; window %s\n" % (raw[0][3] / 100.0, raw[-1][3] / 100.0, which,
                                                            sys.argv[4] if len(sys.argv) > 4 else "all"))
    if not samples:
        sys.exit("no samples")

    names = resolve(sys.argv[2], [a for s in samples for a in (s[0], s[1]) + s[3:] if a])
    total = len(samples)
    print("%d samples, %.1f s\n" % (total, total / 100.0))

    by_state = collections.Counter(STATES.get(s[2], "?") for s in samples)
    for state, n in by_state.most_common():
        print("%-9s %5d  %5.1f%%" % (state, n, 100.0 * n / total))

    working = [s for s in samples if s[2] != 2]
    waiting = [s for s in samples if s[2] == 2]

    def table(title, rows, key, limit=30):
        print("\n%s" % title)
        counts = collections.Counter(key(s) for s in rows)
        for name, n in counts.most_common(limit):
            print("%5d  %5.1f%%  %s" % (n, 100.0 * n / total, name))

    table("Working, by function:", working, lambda s: names[s[0]])
    table("Working, by caller (return address):", working, lambda s: names[s[1]])
    table("Waiting, by caller:", waiting, lambda s: names[s[1]], 15)

    # The first code address on the stack outside FreeRTOS and the C
    # library tells what the game was doing when it waited.
    skip = ("vPort", "xPort", "xQueue", "vTask", "xTask", "prv", "ulTask", "esp_crosscore", "rv_utils",
            "esp_cpu", "pvTask", "??", "xSemaphore", "lock_acquire", "_lock_", "sdmmc_", "ff_", "f_",
            "vfs_", "esp_vfs", "_read", "read", "fread", "__wrap_", "__real_", "ppa_", "esp_", "sdlog")
    def waiter(s):
        chain = [names[a] for a in s[3:] if a]
        for name in chain:
            if not name.split(" ")[0].startswith(skip):
                return name
        return chain[0] if chain else "?"
    table("Waiting, by the first game function on the stack:", waiting, waiter, 25)
    table("Working, by backtrace:", working,
          lambda s: " < ".join(dict.fromkeys(names[a].split(" (")[0] for a in s[3:9] if a))[:200], 25)
    table("Waiting, by backtrace:", waiting,
          lambda s: " < ".join(dict.fromkeys(names[a].split(" (")[0] for a in s[3:] if a))[:200], 25)


if __name__ == "__main__":
    main()
