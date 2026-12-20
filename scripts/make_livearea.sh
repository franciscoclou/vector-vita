#!/usr/bin/env bash
# Regenerate the VPK's sce_sys artwork from the game's icon and preloader art.
#
#   ./scripts/make_livearea.sh
#
# These PNGs must be 8-bit PALETTE (PNG colour type 3, with a PLTE chunk).
# A truecolour RGB PNG makes scePromoterUtility reject the package at 99%
# with error 0x8010113D. Sizes are fixed by Sony: icon0 128x128,
# startup 280x158, bg 840x500.
set -euo pipefail
. "$(dirname "${BASH_SOURCE[0]}")/env.sh"

cd "$REPO_ROOT"
python3 -I scripts/make_livearea.py "$APK_DIR" sce_sys

# psmobile puts the gate on the right half (make_livearea.py leaves the
# art on the left). a1 (centred gate) was never drawn by this Vita's shell.
# Bump content-rev when the art changes: the shell caches the LiveArea.
cat > sce_sys/livearea/contents/template.xml <<'XML'
<?xml version="1.0" encoding="utf-8"?>
<livearea style="psmobile" format-ver="01.00" content-rev="3">
  <livearea-background>
    <image>bg.png</image>
  </livearea-background>
  <gate>
    <startup-image>startup.png</startup-image>
  </gate>
</livearea>
XML

# Fail loudly rather than shipping a VPK that will not install.
python3 scripts/check_sce_sys.py

echo
echo ">> sce_sys artwork regenerated -- rebuild and reinstall the full VPK"
