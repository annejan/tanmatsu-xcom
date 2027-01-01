# tanmatsu-xcom — producer notes

## Human's answers

- 2026-12-09: wants X-COM UFO Defense and Terror from the Deep. GOG installers in `~/Downloads`:
  `setup_x-com_ufo_defense_1.14_gog_cfgfix_(77865).exe`, `setup_x-com_terror_from_the_deep_2.1_(28046).exe`.
- Asked about Interceptor, Enforcer, Apocalypse: answered no (see Decisions).
- 2026-12-09: engine = vanilla OpenXcom (chosen over OXCE).
- 2026-12-09: game data goes on the SD card by mounting the card on the PC (human copies).

## Decisions

- Engine candidates: OpenXcom (OpenXcom/OpenXcom, 4a4bae5, GPL-3.0, yaml-cpp, 315 .cpp, 145k lines)
  and OXCE (MeridianOXC/OpenXcom, f0134ef, rapidyaml bundled, 392 .cpp, 233k lines). Both SDL 1.2,
  8-bit 320x200 surfaces, OpenGL optional (`__NO_OPENGL`), built-in Adlib/OPL music player.
- Size probe (riscv32-esp-elf-g++ 15.2, -Os, -ffunction-sections, trial link with --gc-sections and
  unresolved symbols ignored): vanilla + yaml-cpp + libstdc++ = 2,425,766 bytes text. The siblings use a
  3200K ota_0 (tanmatsu-devilutionx partition_tables). OXCE not measured to the end (too slow); about
  60% more code, likely over 3200K.
- `Engine/Scalers/hqx.cpp`: `RGBtoYUV` is a 64 MB bss table. Leave hqx/xBRZ scalers out.
- Not portable: Apocalypse (OpenApoc: GL 2.0 / GLES 3.0 renderer only, SDL2). Interceptor, Enforcer: no
  source port or reimplementation found.

- Scout 1 (sibling layer, report: scratchpad/reports/1-sibling-layer.md): DevilutionX port/ + shim/ copy unchanged
  (display, panel_refresh, audio_out, sdlog, usb_mouse, sdl12_core/thread/audio, shim/ + Descent's SDL_image.h);
  rename crashlog, sdl12_tanmatsu.h, sdl12_events, sdl12_video, linker.lf, main.c. Gaps: all ~28 Mix_* (own small
  mixer on SDL_OpenAudio, Mix_HookMusic for Adlib), keyboard pointer (model: tanmatsu-shockolate sdl_input.c),
  SDL_EventState, MapRGB (Descent), GetKeyName, semaphores, SDL_gfx primitives. Port kit: local only, not pinnable.

- Scout 4 (audio/input, report: scratchpad/reports/4-audio-input.md): own Mix_* layer inside sdl12_audio.c callback.
  Mix_OpenAudio(22050, S16, 2, 1024), 16 channels, 4 reserved, groups; chunks are u8 mono 11025 WAV, keep native.
  Music: ADLIB.CAT via OpenXcom adlplayer+fmopl on Mix_HookMusic (needs audioBitDepth 16, rate in delayRates;
  hook unscaled, recursive lock; Mix_LoadMUS returns NULL -> falls to Adlib). TFTD .VID reopens mono.
  Input plan: plain arrows = pointer (time-based ramp, edge scroll), L/M/R space = L/M/R buttons, Fn+arrows = real
  arrows, Fn+Shift+Up/Down = wheel, Fn+]/[ = PgUp/PgDn, Fn+H/E Home/End, Fn+Bksp Delete, Fn+F1-F6 = F7-F12.
  Needs SDL_EventState, xrel/yrel on key pointer motion, SDL_GetMouseState reporting space buttons, cursor stubs.
  Seed options.cfg keyGeoZoomIn = SDLK_EQUALS. Sibling bug: sdl12_events.c sets mod state before a modifier's own
  key-down event (SDL 1.2 gives the old state) -> LShift-gated actions never fire.

- Scout 2 (upstream platform, report: scratchpad/reports/2-upstream-platform.md; helper headers in scratchpad/scout2/inc):
  all 306 kept files cross-compile. Do NOT put upstream src/ on -I (src/dirent.h hides libc's). Drop apple/, OpenGL.cpp,
  hqx (init.cpp 64 MB bss), xbrz; stub hqxInit/hq2x/3x/4x_32_rb/xbrz::scale in a port file (types from upstream headers).
  Stubs needed: execinfo.h, dlfcn.h, popen/pclose decl, getpwuid/getuid/umask/backtrace/dladdr. setenv HOME before main.
  argv: -data -user -cfg, -displayWidth 320 -displayHeight 200 (or 400x240 for exact 2x) -geoscapeScale 0
  -battlescapeScale 0 -FPS 30. Game draws 8-bit at base res, software cursor. Hot: colour-keyed 8-bit blits,
  texturedPolygon (globe). SDL_GetAppState must report focus. SDL_CreateThread returning NULL -> loader runs sync;
  32 KB thread stack too small for yaml-cpp. SDL_Delay(1) of the copy busy-waits: make it yield.
  Need CONFIG_COMPILER_CXX_EXCEPTIONS=y and CONFIG_COMPILER_CXX_RTTI=y. Logger opens/closes file per line (slow).

## Fixed decisions for the first build (2026-12-09)

- Data: /sd/openxcom (player sees /openxcom). argv: `openxcom -data /sd/openxcom/ -user /sd/openxcom/user/
  -cfg /sd/openxcom/user/ -displayWidth 320 -displayHeight 200 -geoscapeScale 0 -battlescapeScale 0 -FPS 30`.
  setenv("HOME", "/sd/openxcom/user") before main.
- Video: SDL_SetVideoMode(320,200,8); sdl12_video.c presents 8-bit through PPA L8 table; pixel aspect 1.2 for
  320x200 (=> 640x480 on the panel, bars left/right). Game draws its own cursor.
- Audio: Mix_OpenAudio(22050, AUDIO_S16SYS, 2, 1024) via own Mix_* (port/sdl12_mixer.c) in the SDL audio callback;
  sdl12_audio.c resamples to the 44100 codec. Music = Adlib (Mix_HookMusic). Mix_LoadMUS returns NULL.
- Tasks: game task core 0, 256 KB PSRAM stack (port/oxc_tanmatsu.cpp, `main` renamed `openxcom_main`).
  SDL_CreateThread stack 256 KB PSRAM (yaml-cpp). SDL_Delay yields (vTaskDelay(1) for ms>=... see sdl12_core.c).
- C++: exceptions + RTTI on, gnu++17. Upstream src/ only via -iquote. -w for upstream.
- Names: prefix oxc_; release macro OXC_RELEASE; port/oxc_tanmatsu.{h,cpp} replaces dvx_tanmatsu.
- File owners: producer = all CMake, linker.lf, sdkconfigs, main/, port/oxc_tanmatsu.*, shim/execinfo.h, dlfcn.h,
  port/oxc_prefix.h, port/sdl12_tanmatsu.h. Writer mixer = port/sdl12_mixer.c, shim/SDL_mixer.h, port/sdl12_audio.c.
  Writer gfx/video = port/sdl_gfx.c, shim/SDL_gfxPrimitives.h, shim/SDL_image.h, port/sdl12_video.c, sdl12_core.c,
  sdl12_thread.c. Writer input = port/sdl12_events.c, port/usb_mouse.c.

- Input writer done (port/sdl12_events.c; host test in scratchpad/writer-input/host/). Arrows = pointer (100 px/s,
  ramp to 400 px/s at 1 s, x mode width/320, one step per shown frame or 100 ms), L/M/R space = buttons 1/2/3,
  middle space = Space when key repeat is on (text field) or with Fn. Fn+arrows real arrows, Fn+Shift+Up/Down wheel,
  Fn+]/[ PgUp/PgDn, Fn+H/E Home/End, Fn+Bksp/Tab/C Del/Ins/Caps, Fn+F1-F6 F7-F12, Fn+F fps. USB mouse count x w/640.
  Fixed: modifier's own key-down carries the old mod state. Owns SDL_WarpMouse, GetAppState, GetKeyName, cursor stubs.
  Pass to other ports: the mod-state order fix.

- Mixer writer done (port/sdl12_mixer.c, shim/SDL_mixer.h; host test ASan/UBSan scratchpad/writer-mix/host).
  Mix_Chunk keeps native format (+bits/channels/frames/freq fields). Risks: sdl12_audio.c holds the audio lock for a
  whole codec block incl. the 1024-frame OPL render (game Mix_* calls can wait); stale stereo Adlib hook during TFTD
  mono movie reopen.

## Game data

- Extracted with innoextract to a scratch folder (scratch,
  may vanish: re-extract with `innoextract -d <dir> <exe>`).
- UFO folders: GEODATA GEOGRAPH MAPS ROUTES SOUND TERRAIN UFOGRAPH UFOINTRO UNITS (~12 MB).
- TFTD folders: same minus UFOINTRO, plus ANIMS (49 MB intro movies), FLOP_INT; SOUND has GM.CAT, ADLIB.CAT.

- Staged SD card folder: `gamedata/openxcom/` (git-ignored, 30 MB, 2089 files): `common/`, `standard/` from
  upstream `bin/`, `UFO/` (with UFOINTRO), `TFTD/` (with FLOP_INT, without the 49 MB ANIMS). Goes to `/openxcom` on the card.

## Badge protocol

- Peer sessions (2026-12-09): tanmatsu-devilutionx-27, tanmatsu-amiga-d6, tanmatsu-c64-c9, ScummVM work,
  NES, tanmatsu-snes-61, Tanmatsu. Ask before any badgelink command (shared-badge.md).

- 2026-12-09: Fallout session done with the card, unmounted it (can go back in the badge).
- 2026-12-09: /openxcom on the card verified (2089 files, direct-read sha256, 0 bad). Card handed to the Fallout
  session (user's instruction), still mounted in the PC reader. ScummVM session told.
- 2026-12-09: SD card was in the PC reader (from ScummVM session); copied /openxcom to it. Fallout session
  (tanmatsu-devilutionx-27) asked for the badge: told them yes, and that the card is in the PC reader.

- 2026-12-09: badge queue: tanmatsu-devilutionx-27 (Fallout) then me. AppFS tight (ScummVM debug 3103K,
  Diablo 2134K, SNES 1033K, keyboard 470K + Fallout ~1.5 MB). Plan: install on SD (/sd/apps/com.annejan.openxcom),
  delete nobody's app without the human's answer.

## Builds

- Build 1 (debug, 3,195,568 B; release 3,029,776 B): first link. All upstream -Os (-O2 on Engine/Globe/Map cost
  203 KB and overflowed 3200K). argv + -globeSurfaceCache false -autosave false -playIntro false. Installed with
  `make install-sd` to /sd/apps/com.annejan.openxcom. Card: Latin-only common/Language/Font.dat (scout 3's
  data-lite, 2.6 KB), CJK font PNGs deleted (also in gamedata/). AppFS: human deleted ScummVM's AppFS copy
  (ScummVM session agreed) -> 4288K/8128K. Played: DOS-style loading screen showed, then crash in loader
  'oxc-thread': Load access fault in pthread_mutex_lock_internal from pthread_mutex_destroy from
  ~_Sp_counted_ptr<YAML::detail::memory*, _Lock_policy 1>.
- Build 2 (debug, 3,194,928 B): -D_GLIBCXX_HAVE_ATOMIC_LOCK_POLICY for all C++ of the component. Cause of build 1:
  the ESP toolchain's libstdc++ has no atomic lock policy (c++config.h `#undef _GLIBCXX_HAVE_ATOMIC_LOCK_POLICY`),
  so every shared_ptr control block calls pthread_mutex_init (malloc + FreeRTOS mutex, internal RAM); yaml-cpp
  exhausts it, init fails silently, ~_Sp_counted_ptr destroys garbage. Installed on SD, own AppFS cache deleted.
  Played: loads (52 s: 13 s 'Mapping resource files', 28 s rulesets), menus 30 fps, globe 4-17 fps, quit clean.
  Internal RAM settles at ~64 KB free in play; PSRAM ~11 MB free on the globe (UFO).
- Build 3 (debug, 3,197,216 B): review fixes (SDL_KillThread waits 10 s for the loader then quits; audio 15-bit
  fraction; oxc-input/heartbeat/leave stacks 8 KB internal; drain task stops by flag; quit loser restarts after
  10 s; display_stop_ms() drops frames once quitting; crashlog stall 60 s, RWops reads count as progress;
  MapRGB cache/palette serial/error text thread-safe; load_wav chunk bounds; SDL_QUIT never dropped; light
  alloc-failed hook; DVX_RELEASE -> OXC_RELEASE). Sampling profiler (port/profiler.c, 2 tasks: game slot 0,
  loader slot 1; first 90 s + last 60 s) written to /sd/openxcom/profile.bin at quit; tools/profile_report.py
  profile.bin elf [game|loader|all] [from-to s]. Open: sp-present 4096 B and sp-watch 3072 B stacks unchecked.
  Played: no crash, clean quit, profile 24,671 samples. Human: "no UFO or TftD selection option" (vanilla picks
  the game in Options > Mods, game type), "super slow geosphere".
  Profile (tools/profile_buckets.py): loader 52 s = yaml 12.8 s CPU, SD 24 s (f_stat 12.6 s from
  CrossPlatform::folderExists per file, f_read 9 s from ifstream 512-B reads, f_open 5 s), OPL tables 2.9 s
  (double pow), PCK 2.5 s. Globe: 92% CPU, 58% in ROM soft-float + picolibc s_sqrt.c: CreateShadowWithoutCache
  does ~20 double ops per pixel (no double FPU) -> ~250 ms a frame.
- Build 4 (debug, 3,197,008 B): port/sdcache.c (--wrap sdmmc_read/write/erase_sectors: reads under 8 sectors
  fill 16 KB lines, 64 lines = 1 MB PSRAM DMA, LRU, writes drop lines); Globe.cpp copied at configure time with
  CreateShadowWithoutCache::func body -> port/globe_shade.inc (float, -fno-math-errno, inline fsqrt.s).
  Host test: 1.8 M pixels, 0 differ from upstream's double.
  Played: UFO load 52 s -> 26 s (mapping 13 s -> 1 s, rulesets 28 s -> 16 s). sdcache 58,685 hits / 1,484 misses.
  Globe 7-25 fps (was 3-17). PSRAM ~5 MB free on the UFO globe (profiler 2.9 MB + cache 1 MB in it).
  TFTD via Options > Mods: "D0.LBM: No image loader" (IMG_Load had BMP only) -> OpenXcom error screen ->
  restart -> heap assert in Mod::~Mod (Mod.cpp:243, delete of _surfaces) -> Illegal instruction (abort).
  The ~Mod crash on the error path is not understood yet.
- Build 5 (debug, 3,199,488 B): port/img_lbm.c (IFF PBM/ILBM, ByteRun1) for IMG_Load; host test: all 61 LBMs
  of the GOG data equal an independent Python decoder (pixels and palette).
  Played (options.cfg already had xcom2 from build 4): TFTD rulesets 22 s, then "Loading fonts... Font.dat",
  "[ERROR] Not enough space": a 460,800-B alloc failed with PSRAM largest block 200 KB; game stays on the
  loading screen. PSRAM free fell 26.7 MB -> 0.86 MB during load (UFO: 26.3 -> 7.4 MB).
  /sd/openxcom/user/options.cfg now has xcom2 active: every start is TFTD until it fits or is reset.
- Build 6 (debug, 3,200,576 B): shared palettes in sdl12_video.c (interned by FNV hash + memcmp, refcounted;
  screen, BMP and LBM surfaces private because written in place; Mod.cpp:3154 writes colour 255 of an LBM's),
  saves ~1 KB per 8-bit surface (scout 3: 4.4 MB UFO, 6.3 MB TFTD). Profiler only with /sd/openxcom/profile.on
  (saves 2.9 MB PSRAM).
  Played: TFTD loads (rulesets 22 s, menu at ~25 s from app start), globe 13-27 fps, PSRAM 6.5-7.6 MB free on
  the TFTD globe, internal 48 KB free; clean quit. TFTD battlescape not tried yet (scout 3: +6-12 MB).
  Human on build 6 (TFTD): "quite playable . . had worse on DOS in the 90s".
- Build 7 (debug): heartbeat logs free sizes only, no heap_caps_get_largest_free_block() every 2 s (walk under the
  heap lock, interrupts off, 15-27 ms: panel blinks in tanmatsu-fallout build 15). Kept in the alloc-failed hook.
  Played: TFTD underwater battle (Triton), no crash, clean quit. Battle map ready ~2 s after leaving the
  geoscape; battle 15-30 fps; PSRAM 3.4 MB free in battle (6.8 MB on the globe). openxcom.log: "Bad node in RMP
  file: ROUTES/TRITON.RMP Node #2 is outside map boundaries" (upstream data warning, harmless).
  Human: "it felt good . . a bit slow .. but it's a slow game so that's OK".
- Release build R1 (3,136,864 B, 4% free): -O2 for 32 files in the release build only (yaml-cpp parser,
  Battlescape AI/TileEngine/Pathfinding/sprites/Map, Engine surfaces, Text). Per-file -Os -> -O2 object cost
  measured with the release compile commands (tools: scratch script); debug (75 KB free) cannot take it.
  Measure: openxcom.log timestamps "Loading rulesets..." -> "Loading fonts..." (debug: UFO 16 s, TFTD 22 s).
  Played (TFTD, battle on GAL05 map): rulesets 18 s (debug 22 s), menu 22 s after start (debug ~25 s), no crash.
  Human: "extremely playable with sometimes sub 10 FPS but as said . . slow game . . extremely playable".
  Human: sound effects yes; music not noticed yet (check in the CI-binary test).
- v0.1.0 (CI binary from the tag, installed on /sd/apps): starts; music heard ("Ahh yes . . there is music").
  Then played UFO Defense on it: "was great fun !!".
- App repository: Nicolai-Electronics/app-repository#260 "Add OpenXcom 0.1.0" (branch add-openxcom-0.1.0 on
  annejan/app-repository), verify_metadata and license/cla pass.
- v0.2.0 (square pixels default, Fn + A): CI binary checked on the badge, human: "not just OK . . perfect".
  Pushed to the same branch; #260 retitled "Add OpenXcom 0.2.0".

Scaffold: copied from tanmatsu-devilutionx 7513b14 (Makefile, CMake, sdkconfigs, partition_tables (3200K ota_0),
metadata, LICENSES, .github, main/, badge_hid, esp_driver_ppa, port/ and shim/ as models). Slug com.annejan.openxcom,
macro OXC_RELEASE.
Producer wrote: components/openxcom/CMakeLists.txt (glob src/, -Os with -O2 for Engine/Globe/Map..., -include
oxc_prefix.h, main=openxcom_main), linker.lf, port/oxc_tanmatsu.{h,cpp}, port/oxc_stubs.cpp, shim/execinfo.h, dlfcn.h,
main/main.c (checks common/Resources, standard/xcom1, UFO|TFTD/GEODATA), sdkconfig CXX exceptions+RTTI, metadata
(validator passes). yaml-cpp submodule at 0.8.0 (f732014). Writers running: mixer, gfx/video, input.

## Lessons for the skill
- OpenXcom draws the globe round in square pixels, so the DOS 4:3 pixel shape (1.2) makes it 20% taller than
  wide; players liked square pixels best. A runtime shape switch needs the layout redone on the present task
  (display_relayout() flag checked in present_now) and a re-present when the game draws nothing. Source:
  port/display.c, port/sdl12_video.c. Badge: yes. Belongs: display.md.

- OpenXcom's globe without globeSurfaceCache shades every pixel in double (Cord is double): ~20 soft-float
  calls per pixel on the P4, ~250 ms a frame. The cache costs ~1.2 MB per zoom level (7 levels). Fix: the
  shader body in float via a configure-time patch (string(REPLACE) of two lines, FATAL_ERROR if not found).
  Source: port/globe_shade.inc, f8f1619. Badge: yes, the globe went from ~4 to 7-27 fps (host test: 0 of 1.8 M
  pixels differ). Belongs: symptoms.md.
- Engine-wide SD speed-up without touching the engine: --wrap=sdmmc_read_sectors (diskio_sdmmc.c calls it
  across objects) with a 16 KB-line read cache; stat/open dir walks and 512-byte ifstream reads hit it.
  Source: port/sdcache.c, f8f1619. Badge: yes, UFO start-up 52 s -> 26 s. Belongs: storage-memory.md.

- ESP-IDF 6.0.2's riscv32-esp-elf libstdc++ (GCC 15.2) defaults shared_ptr to _S_mutex: each control block gets a
  pthread mutex via pthread_mutex_init (malloc + xSemaphoreCreateMutex), and the destructor calls
  pthread_mutex_destroy. Thousands of shared_ptrs (yaml-cpp) exhaust internal RAM; init fails silently and the
  destructor crashes on a garbage handle (Load access fault in xQueueSemaphoreTake). Fix:
  `$<$<COMPILE_LANGUAGE:CXX>:-D_GLIBCXX_HAVE_ATOMIC_LOCK_POLICY>` for the component -> _S_atomic, no mutex.
  Check: `nm -C application.elf | grep -c 'Lock_policy)1'` is 0. Source: tanmatsu-xcom build 1 crash log,
  components/openxcom/CMakeLists.txt, f8f1619. Badge: yes, crash gone since build 2. Belongs: symptoms.md, scaffold.md.

- Scout 3 measured OpenXcom heap natively (32-bit): UFO 38.5/46.2/44-47 MiB menu/geo/battle; real SDL_mixer stores
  sounds at 22 kHz s16 stereo (11.7 MB). An own Mix_* that keeps u8 11025 mono chunks, -globeSurfaceCache false
  (-7.4 MB), Latin-only Font.dat (-7.3 MB), -autosave false (-3.6..6.7 MB spike) bring UFO under 28 MB. Source:
  scratchpad/reports/3-memory.md. Badge: no. Belongs: other-ports.md / storage-memory.md.
- -O2 on OpenXcom's Engine/Globe/Map files cost 203 KB of flash over -Os; the debug build only fit the 3200K
  ota_0 at -Os everywhere. Source: build logs build1/build2. Badge: no. Belongs: scaffold.md (size).

- A per-object `riscv32-esp-elf-size` total overstates a C++ engine: OpenXcom objects sum to 3.83 MB text,
  the gc-sections trial link with yaml-cpp and libstdc++ is 2.43 MB. Link with
  `-nostartfiles -Wl,--gc-sections,-e,main,--unresolved-symbols=ignore-all` for the estimate.
  Source: this session's probe. Badge: no. Belongs: choosing.md.

- An SDL 1.2 shim that gives every 8-bit surface its own 256-colour palette (1 KB) wastes megabytes in an engine
  with thousands of sprite surfaces (OpenXcom: one surface per sprite frame). Interned, refcounted palettes
  (FNV hash; SDL_SetColors on a shared one builds the new colours on the stack and swaps) saved ~6 MB in Terror
  from the Deep: PSRAM free at fonts 0.86 MB -> ~7 MB. The screen and image-loaded surfaces keep a private
  palette (the game writes colour 255 into them). Source: port/sdl12_video.c palette_find/palette_release,
  f8f1619. Badge: yes. Belongs: storage-memory.md.
- A data file's font or language sheets can be the biggest memory item: OpenXcom loads every glyph sheet that
  Font.dat names at start-up; the Japanese, Korean and Chinese sheets are 7.5 MB in PSRAM. Ship a build step that
  trims them (tools/mkfont.py, `make assets`) rather than telling players to edit the file. Source: cdd3795.
  Badge: yes (TFTD needs it). Belongs: storage-memory.md.
- TFTD's D0.LBM needs an IFF PBM/ILBM loader that SDL_image would give on a PC: port/img_lbm.c (ByteRun1, CMAP,
  masking 2), host-tested against all 61 LBMs. Symptom without it: "No image loader" on the error screen. Source:
  f8f1619. Badge: yes. Belongs: symptoms.md.
- `reuse --include-submodules lint` fails on a big upstream that is not REUSE-clean (OpenXcom + yaml-cpp: 767
  files without licence info: DLLs, shaders, installer, CC-BY-SA art, gtest). CI runs plain `reuse lint`, and
  REUSE.toml names the licences of the submodule parts that are built in; release.md's "--include-submodules
  passes" step does not fit such ports. Source: .github/workflows/build.yml, cdd3795. Badge: no. Belongs:
  release.md.
- Release build: -O2 on 32 hot upstream files (yaml-cpp scanner/parser, battlescape AI/TileEngine/Pathfinding,
  Engine/Surface) with the rest at -Os: rulesets 22 s -> 18 s, still 4% free in the 3200K slot. Pick the files by
  measuring each one's -O2 size cost (per-object compile, size delta). Source: components/openxcom/CMakeLists.txt
  fast_srcs, eef2a8d. Badge: yes ("extremely playable"). Belongs: scaffold.md (size).

## Picture shape (2026-12-09)

- Fn + A cycles square pixels (760x475) > full panel (800x475) > DOS 4:3 (640x480, pixels 1.2 tall); kept in
  /sd/openxcom/user/tanmatsu-display.txt. Human: "The square pixels are sexiest" -> square is the default.

## 0.2.1: the card's buffers and the launcher's volume (2027-01-01)

- FatFs takes a sector buffer of 512 bytes for each open file. With plain malloc() it stays internal, and when the
  main internal RAM has no such block it lands in the SPM at 0x30100000, where the SD driver refuses the transfer
  (0x106) when the buffer is on a 64-byte boundary. CONFIG_FATFS_ALLOC_PREFER_EXTRAM=y puts it in PSRAM. Here it
  can only show in writes: the read cache (port/sdcache.c) copies short reads out of its own lines.
- The game's own file buffers are no danger: a std::ofstream or std::ifstream of this toolchain has a buffer of 128
  bytes (basic_filebuf's constructor in picolibc's libstdc++.a), so it never hands a whole sector to the card, and a
  saved game goes out as one large string from PSRAM.
- tools/keys.txt (debug build, port/badge_script.c) plays the game; its step "cardtest" fills the internal RAM for a
  moment, and writes and reads a file three times.
- On the badge, by script (2027-01-01, build 41808d0): all 12 pictures as expected, 20 to 30 a second, 64 KB of
  internal RAM free, no 0x106. The first cardtest is a real PASS: with 102400 bytes taken, malloc(512) gave
  0x30100240 in the SPM, on a 64-byte boundary, and 3 of 3 files were written and read right. Later in the run the
  SPM was in use and the cardtest shows nothing. The release build draws about 30 pictures a second at volume 0.


## Next polish candidates

- From the Fallout port (2026-12-09): an fopen of a big file costs 68 ms on FatFS with fast seek, and a
  stat/access of a missing name about 10 ms. To check: time fopen/stat/access in the wrappers and log
  calls of 5 ms or more. If OpenXcom reopens CAT/SET files per read, keep read handles (wrap fclose).
  Source: annejan/tanmatsu-fallout NOTES.md, "Lessons for the skill".
- Bluetooth LE pads (badgeteam/esp32-component-ble-hid-host, from the Tanmatsu HID session 2026-12-10): costs
  ~640K flash, +21K static internal RAM, ~45K internal heap. Does not fit now: the release build has 139K free in
  the 3200K slot and the game runs with ~48 KB internal RAM free. Only with a bigger ota_0 and an internal-RAM cut.
