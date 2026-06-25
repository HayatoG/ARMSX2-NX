#!/usr/bin/env bash
# ARMSX2-NX → Switch cross-build helper, runs inside the devkitpro/devkita64 container.
# Mirrors the Dusklight build-docker.sh pattern (Linux container sidesteps the Windows
# gcc temp-dir issue, and keeps devkitA64 + uam + portlibs reproducible).
#
# Usage (from repo root, host with Docker installed):
#   ./switch/build-docker.sh              # cmake configure only
#   ./switch/build-docker.sh build        # configure + build the .nro
#   ./switch/build-docker.sh build-only   # incremental build (skip configure)
#   ./switch/build-docker.sh shell        # interactive shell in the container
#
# The repo is mounted at /armsx2; the build dir (on D:) is mounted at the SAME path
# inside the container so CMake's absolute paths stay valid and the cache persists.
# The switch-nvk repo is mounted read-only at /switch-nvk so libvulkan.a resolves.

set -e

IMAGE="${ARMSX2_DOCKER_IMAGE:-devkitpro/devkita64}"
PROJECT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
SRC_SUBDIR="app/src/main/cpp"
HOST_BUILD_DIR="${ARMSX2_BUILD_DIR:-/d/armsx2-build}"
SWITCH_NVK_SRC="${ARMSX2_SWITCH_NVK:-/d/switch-nvk}"
MODE="${1:-configure}"

echo "=== ARMSX2-NX Switch build helper ==="
echo "Project:    $PROJECT_DIR"
echo "Build dir:  $HOST_BUILD_DIR"
echo "switch-nvk: $SWITCH_NVK_SRC"
echo "Image:      $IMAGE"
echo "Mode:       $MODE"
echo ""

if ! docker version >/dev/null 2>&1; then
    echo "ERROR: docker daemon not reachable. Start Docker Desktop and retry." >&2
    exit 1
fi
if ! docker image inspect "$IMAGE" >/dev/null 2>&1; then
    echo "Pulling $IMAGE (first run, ~2.8 GB)..."
    docker pull "$IMAGE"
fi

mkdir -p "$HOST_BUILD_DIR"

# On Windows MSYS bash, pass Windows-style paths to docker -v.
if [[ "$OSTYPE" == "msys" || "$OSTYPE" == "cygwin" ]]; then
    HOST_PATH=$(cygpath -w "$PROJECT_DIR")
    HOST_BUILD_DIR_WIN=$(cygpath -w "$HOST_BUILD_DIR")
    SWITCH_NVK_WIN=$(cygpath -w "$SWITCH_NVK_SRC")
else
    HOST_PATH="$PROJECT_DIR"
    HOST_BUILD_DIR_WIN="$HOST_BUILD_DIR"
    SWITCH_NVK_WIN="$SWITCH_NVK_SRC"
fi

CONTAINER_BUILD_DIR="/armsx2/build-switch"

CMAKE_ARGS=(
    -S "/armsx2/${SRC_SUBDIR}"
    -B "$CONTAINER_BUILD_DIR"
    -G Ninja
    -DCMAKE_TOOLCHAIN_FILE=/opt/devkitpro/cmake/Switch.cmake
    -DCMAKE_BUILD_TYPE=Release
    -DCMAKE_POLICY_VERSION_MINIMUM=3.5
    # switch-nvk (NVK) static driver: provides nvk-switch/lib/libvulkan.a
    -DSWITCH_NVK_DIR=/switch-nvk
    # Vulkan-only: drop the deko3d fallback entirely (no DK3D, no uam/romfs shaders).
    -DUSE_DEKO3D=OFF
)

# Portlibs the native core needs (README: switch-libpng switch-libjpeg-turbo).
PORTLIBS="switch-libpng switch-libjpeg-turbo switch-zlib switch-freetype switch-bzip2 switch-libzstd switch-libexpat"

run_docker() {
    local TTY_FLAGS=""
    if [[ -t 0 && -t 1 ]]; then TTY_FLAGS="-it"; fi
    MSYS_NO_PATHCONV=1 docker run --rm $TTY_FLAGS \
        -v "$HOST_PATH:/armsx2" \
        -v "$HOST_BUILD_DIR_WIN:/armsx2/build-switch" \
        -v "$SWITCH_NVK_WIN:/switch-nvk:ro" \
        -w /armsx2 \
        "$IMAGE" "$@"
}

DEPS_CMD="dkp-pacman -S --needed --noconfirm $PORTLIBS >/dev/null 2>&1 || pacman -S --needed --noconfirm $PORTLIBS"

case "$MODE" in
    configure)
        run_docker bash -lc "$DEPS_CMD; cmake ${CMAKE_ARGS[*]} 2>&1 | tee /armsx2/build-switch/configure.log; tail -1 /armsx2/build-switch/configure.log"
        ;;
    build)
        run_docker bash -lc "$DEPS_CMD; cmake ${CMAKE_ARGS[*]} 2>&1 | tee /armsx2/build-switch/configure.log && cmake --build $CONTAINER_BUILD_DIR -j\$(nproc) 2>&1 | tee /armsx2/build-switch/build.log; tail -3 /armsx2/build-switch/build.log"
        ;;
    build-only)
        run_docker bash -lc "cmake --build $CONTAINER_BUILD_DIR -j\$(nproc) 2>&1 | tee /armsx2/build-switch/build.log; tail -3 /armsx2/build-switch/build.log"
        ;;
    shell)
        echo "Hint: $DEPS_CMD; cmake ${CMAKE_ARGS[*]}"
        run_docker bash -l
        ;;
    *)
        echo "Unknown mode: $MODE"; echo "Usage: $0 [configure|build|build-only|shell]"; exit 1
        ;;
esac
