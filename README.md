# OpenXcom for Tanmatsu

X-COM: UFO Defense (1994) and X-COM: Terror from the Deep (1995) on
[OpenXcom](https://openxcom.org), for the [Tanmatsu](https://tanmatsu.cloud)
badge (ESP32-P4). OpenXcom is an open-source clone of the two DOS games.
It needs the data of the original games. With Adlib music and sound.

The game draws 320x200. The panel shows it at 640x480, with black bars at
the sides.

Status, version 0.1.0, played on a Tanmatsu:

- UFO Defense: the menus and the geoscape (the globe) work. Start-up to the
  main menu takes about 25 seconds. The globe turns at 7 to 25 frames a
  second.
- Terror from the Deep: the menus, the geoscape and an underwater battle
  (Triton) work. The globe turns at 13 to 27 frames a second, the battle
  runs at 15 to 30.
- Not tested yet: long play, a full UFO battle, saved games over many
  sessions.
- In the app repository: [pull request #260](https://github.com/Nicolai-Electronics/app-repository/pull/260) (open).

This is a port, not a copy of the game: bring your own game data.

## Game data

This repository and the app do not include game data. Buy X-COM: UFO
Defense and X-COM: Terror from the Deep, for example on GOG or Steam. The
GOG releases are the tested ones.

The game data goes in the folder `/openxcom` on the SD card (the app sees
it as `/sd/openxcom`). Put the card in a card reader on your computer and
make this layout:

```
openxcom/
  common/      from OpenXcom
  standard/    from OpenXcom
  UFO/         from X-COM: UFO Defense
  TFTD/        from X-COM: Terror from the Deep
```

1. `common` and `standard`: OpenXcom's own data (rules, fonts, text).
   Run `make assets`: it copies them from the OpenXcom submodule to
   `build/assets`, without the Japanese, Korean and Chinese fonts
   (`tools/mkfont.py`). Copy `build/assets/common` and
   `build/assets/standard` to the card. They must have the same OpenXcom
   version as the app. The full fonts take about 7 MB more memory, and
   then Terror from the Deep does not fit.
2. Or upload them over USB instead: `make install-assets` does the same
   and sends them to the badge with badgelink.
3. `UFO`: from the game folder of UFO Defense, copy the folders `GEODATA`,
   `GEOGRAPH`, `MAPS`, `ROUTES`, `SOUND`, `TERRAIN`, `UFOGRAPH`, `UNITS`
   and, if you have it, `UFOINTRO`. About 13 MB.
4. `TFTD`: from the game folder of Terror from the Deep, copy the folders
   `GEODATA`, `GEOGRAPH`, `MAPS`, `ROUTES`, `SOUND`, `TERRAIN`,
   `UFOGRAPH`, `UNITS` and `FLOP_INT`. Do not copy `ANIMS` (49 MB of
   intro films): the app does not play the intro. About 15 MB.

One of `UFO` and `TFTD` is enough.

The GOG installer is an Inno Setup file. `innoextract` gets the files out:

```
innoextract -d ufo setup_x-com_ufo_defense_*.exe
innoextract -d tftd setup_x-com_terror_from_the_deep_*.exe
```

`make install-assets` uploads `common` and `standard` over badgelink, but
without step 2. A card reader is faster for all of it.

The settings (`options.cfg`), the saved games and `openxcom.log` go to
`/openxcom/user`.

## Choose the game

The app starts UFO Defense. For Terror from the Deep, in the main menu,
select Options > Mods and set "Base game" to "X-Com: Terror From the
Deep". The game loads again with the other data. The choice stays in
`options.cfg`. To go back to UFO Defense, set "Base game" again, or
delete `/openxcom/user/options.cfg`.

## Controls

X-COM is a mouse game. The badge keys work as a mouse pointer.

| Key | Action |
|---|---|
| Arrows | Move the pointer. It goes faster after one second. At the edge of the screen, the battle map scrolls |
| Left space | Left mouse button |
| Middle space | Middle mouse button (hold it and move the pointer to drag the globe or the map). Space in a text field |
| Right space | Right mouse button |
| Fn + arrows | The arrow keys (turn the globe, scroll the map) |
| Fn + Shift + Up / Down | Mouse wheel up / down |
| Fn + `]` / Fn + `[` | Page Up / Page Down (one level up or down in a battle) |
| Fn + H / Fn + E | Home / End |
| Fn + Backspace | Delete |
| Fn + Tab | Insert |
| Fn + C | Caps Lock |
| Fn + middle space | Space |
| Fn + F1 to F6 | F7 to F12 |
| Fn + F | Show the frame rate |
| Fn + A | Picture shape: square pixels (the globe round, the default), the whole panel, or as on DOS (4:3, the globe a bit tall). The app remembers it |
| Ctrl + click | Force fire (battle) |
| Alt + click | Turn the soldier (battle) |
| Volume keys | Speaker volume, until you leave the game. It starts at the volume that is set in the launcher |
| Power button | Leave the game |

The other keys are the game's own keyboard keys, as on a PC. A USB mouse
in the USB-A port moves the same pointer and clicks.

## Limits

- Memory is tight. In a Terror from the Deep battle, about 3.4 MB of PSRAM
  is free (6.8 MB on the globe). Do the font step in "Game data".
- The intro does not play. The app turns off autosave: save the game
  yourself.
- Start-up takes about 25 seconds: OpenXcom reads its rules from many
  files on the SD card.
- The globe has no surface cache (that would take about 7 MB). The port
  draws its shading in float, which the P4 does in hardware.

## Building

You need ESP-IDF v6.0.2 (`make prepare` gets it) and badgelink
(`make badgelink`).

```
git clone --recursive https://github.com/annejan/tanmatsu-xcom
cd tanmatsu-xcom
make build DEVICE=tanmatsu              # debug build
make build DEVICE=tanmatsu RELEASE=1    # release build
make install DEVICE=tanmatsu            # upload the app to AppFS over badgelink
make install-sd DEVICE=tanmatsu         # or: upload it to /sd/apps on the SD card
make run DEVICE=tanmatsu                # start it
```

Never flash a badge with `esptool` or `idf.py flash`: apps go on over
badgelink.

The app is about 3 MB. AppFS is shared by every app on the badge. If it is
full, use `make install-sd`: the launcher lists the app from
`/sd/apps/com.annejan.openxcom` and copies it into AppFS when you start
it. `make uninstall-appfs` removes the copy of `make install`.

The debug build writes `log.txt` and `stdout.txt` to `/openxcom` and keeps
a crash report for the next start. The release build has none of this, and
builds the slow parts of the game (yaml-cpp, the battle AI and the
drawing) for speed.

The debug build also plays by itself when there is a file
`/sd/openxcom/keys.txt` (`tools/keys.txt`, `port/badge_script.h`).

## How it works

- OpenXcom and yaml-cpp 0.8.0 are submodules and are not changed. The
  build copies one file (`Geoscape/Globe.cpp`) and replaces the body of
  the globe shading with `port/globe_shade.inc`, in float.
- `components/openxcom/port` implements the part of SDL 1.2, SDL_mixer
  and SDL_gfx that the game uses: 8-bit video through the PPA to the
  panel, I2S sound with the game's own Adlib player, the keyboard as a
  pointer, a USB mouse, and a read cache for the SD card.
- The game runs in PSRAM, with C++ exceptions and RTTI on.

`NOTES.md` has the decisions and the list of builds.

## Licence

The app as a whole is under the GNU General Public License, version 3 or
later, because OpenXcom is.

| Part | Licence |
|---|---|
| OpenXcom (`components/openxcom/OpenXcom`) | GPL-3.0-or-later |
| In OpenXcom: the Adlib synthesizer (`fmopl.cpp`), the hqx header | LGPL-2.1-or-later |
| In OpenXcom: Scale2x and Scale3x | GPL-2.0-or-later |
| In OpenXcom: LodePNG | Zlib |
| yaml-cpp (`components/openxcom/yaml-cpp`) | MIT |
| The port (`main`, `components/openxcom/port`, build files, tools) | GPL-3.0-or-later or MIT, per file; `audio_out.c`, `sdlog.c` and `launcher_volume.c` BSD-2-Clause |
| SDL 1.2 and SDL_mixer headers (`components/openxcom/shim`, from sdl12-compat) | Zlib |
| PPA driver (`components/esp_driver_ppa`, ESP-IDF's with an addition) | Apache-2.0 |
| badge_hid | MIT, and Unlicense or CC0-1.0 |

`LICENSE` has the details and `LICENSES/` the texts. The repository
follows [REUSE](https://reuse.software): `reuse lint`.

X-COM is a trademark of its owner, who has nothing to do with this port.
The game data belongs to its owners.

## Credits

- The OpenXcom team, for OpenXcom.
- Jesse Beder and the yaml-cpp contributors.
- Mythos Games and MicroProse, for X-COM.
- The other Tanmatsu ports this one shares code with: tanmatsu-devilutionx
  (the SDL 1.2 layer), tanmatsu-descent (the PPA palette input),
  tanmatsu-duke3d and tanmatsu-shockolate.
