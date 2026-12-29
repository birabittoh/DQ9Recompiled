#!/usr/bin/env bash
# Build what scripts/build-switch.py links besides the game, with Docker:
#   build-switch-deps/prefix     Mesa's NVK (a static Vulkan driver) and SDL3
#   build-switch-deps/devkitpro  devkitA64 and libnx (with --devkitpro)
#
# The driver's build recipe is Chronicle's, taken from its repository at a
# fixed commit. SDL3 is built again on top of it, with patches/switch/.
# Takes about an hour the first time; Docker caches the driver after that.
set -euo pipefail

CHRONICLE_REPO=https://github.com/TheMoonPeople/Chronicle.git
CHRONICLE_REV=9418a5506e2a08e7739aa68d70841df6bc516201
IMAGE=dq9-switch-deps

root="$(cd "$(dirname "$0")/.." && pwd)"
deps="$root/build-switch-deps"
chronicle="$deps/Chronicle"
mkdir -p "$deps"

[ -d "$chronicle/.git" ] || git clone --no-checkout --filter=blob:none \
    "$CHRONICLE_REPO" "$chronicle"
git -C "$chronicle" cat-file -e "$CHRONICLE_REV^{commit}" 2>/dev/null ||
    git -C "$chronicle" fetch origin "$CHRONICLE_REV"
git -C "$chronicle" checkout --quiet --detach "$CHRONICLE_REV"
recipe="$chronicle/port/switch"
sdl_rev="$(sed -n 's/^ARG SDL_REV=//p' "$recipe/Containerfile")"

docker build -t "$IMAGE" -f "$recipe/Containerfile" "$recipe"

out="$deps/prefix.new"
rm -rf "$out"
mkdir -p "$out"
docker run --rm --user "$(id -u):$(id -g)" -e HOME=/tmp -e SDL_REV="$sdl_rev" \
    -v "$recipe/patches:/chronicle:ro" -v "$root/patches/switch:/patches:ro" \
    -v "$out:/out" "$IMAGE" bash -euc '
        cp -r /opt/switch/. /out/
        git init -q /tmp/sdl
        cd /tmp/sdl
        git fetch -q --depth 1 https://github.com/etonedemid/SDL.git "$SDL_REV"
        git checkout -q FETCH_HEAD
        git apply /chronicle/sdl-*.patch /patches/sdl3-*.patch
        cmake -S . -B build -G Ninja \
            -DCMAKE_TOOLCHAIN_FILE="$DEVKITPRO/cmake/Switch.cmake" \
            -DCMAKE_BUILD_TYPE=Release -DCMAKE_INSTALL_PREFIX=/out \
            -DSDL_SHARED=OFF -DSDL_STATIC=ON -DSDL_TEST_LIBRARY=OFF \
            -DSDL_TESTS=OFF -DSDL_EXAMPLES=OFF \
            -DSDL_VULKAN=ON -DSDL_OPENGL=OFF
        cmake --build build --target install
    '
rm -rf "$deps/prefix"
mv "$out" "$deps/prefix"

if [ "${1:-}" = --devkitpro ]; then
    rm -rf "$deps/devkitpro"
    container="$(docker create "$IMAGE")"
    # Not straight into the folder: docker cp refuses the image's symlinks that
    # point outside it (pacman's keyrings).
    docker cp -q "$container:/opt/devkitpro" - | tar -x -C "$deps"
    docker rm "$container" >/dev/null
fi
echo "Done: $deps/prefix"
