// SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
// SPDX-License-Identifier: GPL-3.0-or-later
//
// A read cache under FatFS for the SD card, between ff_sdmmc_read() and the
// card driver (linked with -Wl,--wrap=sdmmc_read_sectors and friends).
//
// OpenXcom opens and stats about 2,000 small files at start-up and reads
// them through std::ifstream in pieces of a few hundred bytes. Each stat and
// open walks the folder one 512-byte sector at a time, and each piece of a
// file is another sector: one card command of about 0.2 ms or more each. In
// build 3 the loader waited 24 s of its 52 s on the card (tools/profile_buckets.py).
// Here a read of a few sectors fills a 16 KB line, read in one command, and
// the next sectors come from RAM.
//
// The cache never holds data newer than the card: every write and erase
// goes straight to the card and drops the lines it touches.
#pragma once

#ifdef __cplusplus
extern "C" {
#endif

/// Allocate the cache. Before this, and if it fails, reads go to the card.
void sdcache_init(void);

/// Log hits and misses.
void sdcache_report(void);

#ifdef __cplusplus
}
#endif
