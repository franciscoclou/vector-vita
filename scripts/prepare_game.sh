#!/usr/bin/env bash
# Build game_out/ -- what the loader reads from ux0:data/vector/.
#
#   ./scripts/prepare_game.sh
#
# Starts game_out/ afresh from the APK unzipped in apk/. See
# make_game_data.py. Copy the result to ux0:data/vector/ on the Vita
# (./scripts/deploy.sh, option C).
set -euo pipefail
. "$(dirname "${BASH_SOURCE[0]}")/env.sh"

rm -rf "$GAME_OUT"
mkdir -p "$GAME_OUT"
python3 -I "$REPO_ROOT/scripts/make_game_data.py" "$APK_DIR" -o "$GAME_OUT"
echo ">> game_out/ is $(du -sh "$GAME_OUT" | cut -f1)"
