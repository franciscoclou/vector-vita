#!/usr/bin/env bash
# Build the public release and gather what gets published in release/<version>/.
#
#   ./scripts/package_release.sh v1.0
#
# The ELF goes in release/<version>-symbols/, not for publishing: it is what
# reads crash dumps from this exact build.
set -euo pipefail
. "$(dirname "${BASH_SOURCE[0]}")/env.sh"

VERSION="${1:?usage: $0 <version, e.g. v1.0>}"
OUT="$REPO_ROOT/release/$VERSION"
"$REPO_ROOT/scripts/build.sh" release clean >/dev/null
BUILD_DIR="$REPO_ROOT/build-release"

rm -rf "$OUT" "$OUT-symbols"
mkdir -p "$OUT" "$OUT-symbols"
cp "$BUILD_DIR/Vector.vpk" "$REPO_ROOT/scripts/make_game_data.py" "$OUT/"
cp "$BUILD_DIR/vector" "$OUT-symbols/"

# One download for anyone not using GitHub.
cat > "$OUT/INSTALL.txt" <<TXT
Vector for PS Vita $VERSION

This contains no game files. You need your own APK of Vector 1.2.0
(versionCode 5000101, armeabi-v7a).

Full instructions and troubleshooting:
https://github.com/franciscoclou/vector-vita

1. Vita setup, once: put kubridge.skprx in ux0:tai/, add it under *KERNEL in
   ux0:tai/config.txt (or ur0:tai/config.txt if there is no ux0:tai/)
   and reboot. Then run ShaRKBR33D to extract
   libshacccg.suprx.
2. Install Vector.vpk with VitaShell.
3. Install Python 3 on your PC, and ffmpeg if you want the intro and ending
   videos. Then run make_game_data.py with your APK. It needs about 200 MB
   of free space.
4. Copy the vector folder it makes to ux0:data/ on the Vita.
5. Start the game. The first launch takes longer, because it prepares a
   cache on the memory card.
TXT
(cd "$OUT" && python3 -I -c "
import zipfile
z = zipfile.ZipFile('Vector-Vita-$VERSION.zip', 'w', zipfile.ZIP_DEFLATED)
for f in ('Vector.vpk', 'make_game_data.py', 'INSTALL.txt'):
    z.write(f)
z.close()")
(cd "$OUT" && sha256sum Vector.vpk make_game_data.py "Vector-Vita-$VERSION.zip" > SHA256SUMS.txt && cat SHA256SUMS.txt)
echo ">> release/$VERSION/ is ready to publish"
