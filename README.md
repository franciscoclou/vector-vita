# Vector for PS Vita

An unofficial, work-in-progress port of *Vector* 1.2.0 (Nekki) to the
PlayStation Vita.

The game's original ARM code is meant to run unmodified on the Vita, with this
project supplying everything underneath it: a loader for the game's Marmalade
executable and a replacement for the Android runtime it was built on. You
provide the game from your own copy of the APK. Nothing in this repository
runs without it.

**Status:** early bring-up. The loader maps the game's executable, but the
runtime it needs is not written yet, so the game does not start.

## Building

Everything compiles inside Docker:

```sh
./scripts/build.sh            # -> build/Vector.vpk, build/eboot.bin
./scripts/prepare_game.sh     # your APK unzipped in apk/ -> game_out/
```

Copy `game_out/` to `ux0:data/vector/` on the Vita and install the VPK. The
Vita needs `kubridge.skprx` under `*KERNEL` in `ux0:tai/config.txt`, and
`ur0:data/libshacccg.suprx` extracted with ShaRKBR33D.

`scripts/make_game_data.py` makes the same data folder from the APK file
itself, with nothing but Python 3.

## Licence

The port's own code is MIT (see `LICENSE`). The libraries linked into the
eboot are listed with their licences in `licenses/`.
