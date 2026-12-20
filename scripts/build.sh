#!/usr/bin/env bash
# Build the VPK inside the vitasdk Docker image.
#
#   ./scripts/build.sh              incremental build
#   ./scripts/build.sh clean        wipe build/ first
#   ./scripts/build.sh verbose      compile in per-frame LOGV() output
#   ./scripts/build.sh entry        jump into the game's entry point
#                                   (VEC_RUN_ENTRY, on by default;
#                                   -DVEC_RUN_ENTRY=OFF only loads the image)
#   ./scripts/build.sh release      the public build, in build-release/: logs
#                                   to the memory card only, no network
#
# Outputs build/Vector.vpk, build/eboot.bin and build/vector (the
# unstripped ELF that symbolises crash dumps -- keep it).
set -euo pipefail
. "$(dirname "${BASH_SOURCE[0]}")/env.sh"

CMAKE_EXTRA=()
case " $* " in
  *" release "*)
    export BUILD_DIR="$REPO_ROOT/build-release"
    CMAKE_EXTRA+=(-DVEC_RELEASE=ON) ;;
esac
for arg in "$@"; do
  case "$arg" in
    release) ;;
    clean)   rm -rf "$BUILD_DIR" ;;
    verbose) CMAKE_EXTRA+=(-DVEC_VERBOSE_LOG=ON) ;;
    entry)   CMAKE_EXTRA+=(-DVEC_RUN_ENTRY=ON) ;;
    calltime) CMAKE_EXTRA+=(-DVEC_CALLTIME=ON) ;;
    *)       CMAKE_EXTRA+=("$arg") ;;
  esac
done

if ! docker image inspect "$DOCKER_IMAGE" >/dev/null 2>&1; then
  echo ">> building docker image $DOCKER_IMAGE (first run only)"
  docker build -t "$DOCKER_IMAGE" "$REPO_ROOT/docker"
fi

# A truecolour sce_sys PNG makes the VPK fail to install with 0x8010113D,
# and the failure only shows up on the Vita -- catch it here instead.
(cd "$REPO_ROOT" && python3 scripts/check_sce_sys.py)

mkdir -p "$BUILD_DIR"

docker run --rm \
  -u "$(id -u):$(id -g)" \
  -e HOME=/tmp \
  -v "$REPO_ROOT:/src" \
  -w /src \
  "$DOCKER_IMAGE" \
  bash -c "
    set -e
    cmake -S /src -B /src/$(basename "$BUILD_DIR") \
      -DCMAKE_TOOLCHAIN_FILE=\$VITASDK/share/vita.toolchain.cmake \
      -DCMAKE_BUILD_TYPE=Release \
      -DVEC_LOG_HOST=$PC_IP \
      -DVEC_LOG_PORT=$LOG_PORT \
      ${CMAKE_EXTRA[*]:-}
    cmake --build /src/$(basename "$BUILD_DIR") -j\$(nproc)
  "

echo
echo "=========================================================="
echo " build ok"
ls -la "$BUILD_DIR"/*.vpk "$BUILD_DIR"/eboot.bin 2>/dev/null | sed 's/^/  /'
echo "=========================================================="
echo
# A local helper, not part of the repo.
if [ -x "$REPO_ROOT/scripts/deploy.sh" ]; then "$REPO_ROOT/scripts/deploy.sh"; fi
