# Vector for PS Vita

![Vector](res/livearea/key_art.png)

An unofficial port of *Vector* 1.2.0 (Nekki) to the PlayStation Vita.

![A run in Downtown, on a Vita](docs/shots/run.jpg)

The game's original ARM code runs unmodified on the Vita. This project supplies
what sits underneath it: a loader for the game's executable and a replacement
for the Android runtime it was built on. The game itself comes from your own
copy of the APK, and nothing here runs without it.

- The whole single-player game: Story, Bonus levels and Hunter mode, at 60 fps.
- The full edition, with no ads.
- Button controls in runs and in the menus. The touchscreen works everywhere too.
- The intro and ending videos, if you have ffmpeg when you prepare the game data.
- Offline only.

![The main menu](docs/shots/menu.jpg)

## Controls

![The Controls page, in Options and the pause menu](docs/shots/controls.jpg)

| Button | In a run | Paused | Menus |
|---|---|---|---|
| Cross | Jump | Resume | Choose |
| Circle | Slide | Resume | Back |
| D-pad / left stick | Up jumps, down slides | | Move |
| Square | Gadget | Controls page | Equip (store) |
| Triangle | Restart | Restart | Controls page (Options) |
| Start | Pause | Resume | |
| Select | | Leave the level | |
| L / R | | | Story / Bonus tabs |

The Options screen and the pause menu both have a page that shows these
controls. In Options, Up and Down pick Music, Sound, Language or Graphics.
Left and Right change the one you picked.

Every menu works with the buttons alone. Nobody has tried it on a PlayStation
TV yet.

## Installing

You'll need:

- A Vita with HENkaku or Ensō, and [VitaShell](https://github.com/TheOfficialFloW/VitaShell).
- About 180 MB free on `ux0:`.
- The Android APK of Vector **1.2.0** (versionCode 5000101, armeabi-v7a). No
  other version will work, because the port patches fixed addresses in the
  game's code. This project doesn't link to APKs, so you'll have to supply it.
- A PC with [Python 3](https://www.python.org/downloads/) and about 200 MB of
  free space, to prepare the game data. [ffmpeg](https://ffmpeg.org/download.html)
  is optional. Without it, the game skips its two videos.

### 1. Set up the Vita

1. Download `kubridge.skprx` from the
   [kubridge releases](https://github.com/bythos14/kubridge/releases) and copy it
   to `ux0:tai/`.
2. Add it under `*KERNEL` in your taiHEN config, then reboot. That's
   `ux0:tai/config.txt`, or `ur0:tai/config.txt` if you have no `ux0:tai/`
   folder.
   ```
   *KERNEL
   ux0:tai/kubridge.skprx
   ```
3. Install and run [ShaRKBR33D](https://github.com/Rinnegatamante/ShaRKBR33D). It
   extracts `ur0:data/libshacccg.suprx`, the shader compiler the game needs.

### 2. Install the VPK

Get `Vector.vpk` from the [Releases](../../releases) page, copy it to the Vita
and install it with VitaShell. Install the whole VPK, even when updating: an
update of `eboot.bin` alone over an older install can leave the game without
the memory it needs.

### 3. Prepare the game data

Get `make_game_data.py` from the [Releases](../../releases) page and run it on
your APK:

```sh
python make_game_data.py path/to/vector-1.2.0.apk
```

Some systems call it `python3` instead. On Windows you can also double-click the
script and drag the APK into the window that opens.

It checks that the APK is the right version, unpacks the game, and converts the
two videos to a format the Vita can play if ffmpeg is installed. Nothing is
downloaded.

### 4. Copy it to the Vita

The script makes a folder called `vector` next to your APK. Copy that folder to
`ux0:data/`, over USB or FTP with VitaShell. You should end up with
`ux0:data/vector/Vector.s3e.raw` and the rest beside it.

Then start the game from the LiveArea. The first launch is slower, because the
game unpacks what it needs into a cache in `ux0:data/vector/port_cache/` and
compiles its shaders. Later launches reach the menu in about 16 seconds. The
cache grows as you play new levels, to 70 MB at most.

## If it doesn't start

The game explains most setup problems on screen:

| Message | Fix |
|---|---|
| `libshacccg.suprx is missing` | Run ShaRKBR33D (step 1.3) |
| `kubridge.skprx is not loaded` | Check the taiHEN config and reboot (step 1.2) |
| `Vector.s3e.raw is missing` | Copy the game data to the right folder (step 4) |
| `Could not reserve the 160 MB game heap` | Reinstall the full VPK (step 2) |

For anything else, open an issue and attach `ux0:data/vector/debug.log`. The log
is rewritten on every launch, so copy it before starting the game again. If the
game crashed, include the newest `ux0:data/psp2core-*.psp2dmp` as well.

Your save is in `ux0:data/vector/ram/`. Copy that folder if you want a backup.
Reinstalling the VPK doesn't touch it.

## What doesn't work

Anything that needs a server. GET FREE (video ads and Tapjoy), More Games and
the reminder notifications do nothing. The port hides the Facebook and Twitter
buttons on the main menu. There's no store to pay through, so coin
packs are added to your coins straight away. The release build doesn't use the
network at all.

## Legal

**This repository and its releases contain no APK, no game code and no game data.**
You have to own the game and supply it yourself.

Only two folders hold the game's artwork. `sce_sys/` has the LiveArea icon and
background, which are in the VPK because the LiveArea needs them.
`res/livearea/` has the game's key art they are cut from, which
`scripts/make_livearea.py` uses to make them. Everything else the port draws is its own: the button glyphs and
the "NOW ON PS VITA" text in `src/assets/`, which is laid over the game's menu
banner while it runs.

This project isn't affiliated with, endorsed by, or connected to Nekki. *Vector*
and its artwork, characters and code belong to Nekki. If you represent Nekki and
have a concern about this project, please open an issue.

## Building

Docker is the only requirement, because the toolchain runs inside it. The first
build also builds the image, which takes a while.

```sh
./scripts/build.sh          # -> build/Vector.vpk
./scripts/build.sh clean    # from scratch
./scripts/build.sh verbose  # with per-frame logging
./scripts/build.sh release  # the public build -> build-release/Vector.vpk
```

A normal build also sends its log over UDP to your network, on port 18194. Set
`PC_IP` in `scripts/env.local.sh` (copy it from `env.local.sh.example`) to send
it to one PC as well as broadcasting it. A release build skips the network and
writes only `ux0:data/vector/debug.log`.

`vector` in the build folder is the unstripped ELF. Keep the one that matches
your build, because crash dumps can't be read without it.

To test on a device, unzip your APK into `apk/` and run
`./scripts/prepare_game.sh`. It fills `game_out/` using `make_game_data.py`, and
that folder is what goes to `ux0:data/vector/`. `./scripts/package_release.sh v1.0`
makes the files for a release in `release/`.

`docs/shots/` holds screenshots of the game running on a Vita.

### How it works

Vector is built on the Marmalade SDK, so the game isn't in the APK's `.so` files.
Those are Marmalade's Android runtime. The game itself is `assets/Vector.s3e`,
an LZMA stream holding a Marmalade `XE3U` executable whose imports are resolved
by name.

- `src/loader/` parses that format, maps the image with kubridge and fills in its
  imports.
- `src/s3e/` replaces `libs3e_android.so`, implementing the s3e API on Vita APIs
  and vitaGL. It also holds the patches and the port's own screens.
- `src/platform/` holds the Vita-specific code (input, audio, power, logging).

[docs/RE_NOTES.md](docs/RE_NOTES.md) records the formats, addresses and game
behaviour found so far, all for this one build. `scripts/s3e_info.py` dumps an
image's header, imports and veneers, and can rewrap it as an ELF for Ghidra.

This is the second Nekki game ported this way, after
[Shadow Fight 2](https://github.com/franciscoclou/shadowfight2-vita).

## Credits

- [Nekki](https://www.nekki.com/), for the original game.
- [Rinnegatamante](https://github.com/Rinnegatamante), for vitaGL, vitaShaRK,
  ShaRKBR33D and math-neon.
- [TheOfficialFloW](https://github.com/TheOfficialFloW), for kubridge, VitaShell
  and the `.so` loader approach this port follows.
- [bythos14](https://github.com/bythos14), for the kubridge version used here and
  SceShaccCgExt.
- [VitaSDK](https://vitasdk.org/), the toolchain.

## Licence

The port's source code is [MIT licensed](LICENSE). That covers this project only,
not *Vector* or anything extracted from it.

The VPK also contains these libraries, under their own licences. Their licence texts
are in [licenses/](licenses/), and the VPK installs a copy of them with the game.

| Library | Licence |
|---|---|
| [vitaGL](https://github.com/Rinnegatamante/vitaGL) | LGPL-3.0 |
| [vitaShaRK](https://github.com/Rinnegatamante/vitaShaRK) | LGPL-3.0 |
| [SceShaccCgExt](https://github.com/bythos14/SceShaccCgExt) | LGPL-2.1 |
| [math-neon](https://github.com/Rinnegatamante/math-neon) | MIT |
| [zlib](https://zlib.net/) | zlib |
| [liblzma (XZ Utils)](https://tukaani.org/xz/) | 0BSD |
| [minimp3](https://github.com/lieff/minimp3) | CC0-1.0 |

To use a modified copy of an LGPL library, change it in
[docker/Dockerfile](docker/Dockerfile), which pins the exact vitaGL and vitaShaRK
commits, and rebuild.
