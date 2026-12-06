#!/bin/bash
# Build the device .deb natively for aarch64 inside a Debian container.
# Colima on Apple Silicon runs arm64 Linux, so this is the real target arch --
# no cross toolchain and no BSP sysroot needed.
set -euo pipefail
cd "$(dirname "$0")"

# The engine travels inside the panel package (the store installs one package
# and refuses root services; the panel installs the engine with the owner's
# password -- app/packaging/install-engine.sh). Bundle the newest engine .deb
# from engine/dist, or the one named by ENGINE_DEB, with a manifest the panel
# and the helper both read: its version, its SHA-256 (the helper refuses a
# file that does not match) and the packages it depends on.
pick_engine() {
  local best=""
  for f in engine/dist/p4wnp1-aloa_*_arm64.deb; do
    [ -f "$f" ] || continue
    local v; v=$(dpkg-deb -f "$f" Version)
    if [ -z "$best" ] || dpkg --compare-versions "$v" gt "$(dpkg-deb -f "$best" Version)"; then
      best=$f
    fi
  done
  echo "$best"
}
ENGINE_DEB=${ENGINE_DEB:-$(pick_engine)}
if [ -z "$ENGINE_DEB" ] || [ ! -f "$ENGINE_DEB" ]; then
  echo "build-deb.sh: no engine .deb to bundle (build one with engine/build-engine-deb.sh," >&2
  echo "              or set ENGINE_DEB)" >&2
  exit 1
fi
[ "$(dpkg-deb -f "$ENGINE_DEB" Package)" = p4wnp1-aloa ] || { echo "$ENGINE_DEB is not p4wnp1-aloa" >&2; exit 1; }
BUNDLE=app/packaging/engine
rm -rf "$BUNDLE"; mkdir -p "$BUNDLE"
cp "$ENGINE_DEB" "$BUNDLE/p4wnp1-aloa.deb"
{
  echo "package=p4wnp1-aloa"
  echo "version=$(dpkg-deb -f "$ENGINE_DEB" Version)"
  echo "sha256=$(shasum -a 256 "$ENGINE_DEB" | cut -d' ' -f1)"
  echo "size_kb=$(dpkg-deb -f "$ENGINE_DEB" Installed-Size)"
  # Bare names: version limits and alternatives dropped (the helper only asks
  # "is it here"; apt resolves the real constraint).
  echo "depends=$(dpkg-deb -f "$ENGINE_DEB" Depends | tr ',' '\n' | sed 's/(.*//; s/|.*//; s/ //g' | grep -v '^$' | tr '\n' ' ' | sed 's/ $//')"
} > "$BUNDLE/engine.manifest"
echo "bundling engine $(sed -n 's/^version=//p' "$BUNDLE/engine.manifest") from $ENGINE_DEB"
docker run --rm -v "$PWD/app:/src" -w /src debian:trixie-slim bash -eux -c '
  apt-get update -qq
  apt-get install -y -qq --no-install-recommends \
      build-essential cmake ninja-build pkg-config git ca-certificates \
      libpng-dev libjpeg62-turbo-dev libfreetype-dev zlib1g-dev libfmt-dev \
      libcurl4-openssl-dev \
      dpkg-dev file >/dev/null

  rm -rf build/cm0-native
  # Building natively on aarch64, so the container root IS the sysroot the
  # CM0 branch is looking for -- no BSP download and no cross toolchain.
  cmake -S . -B build/cm0-native -G Ninja \
      -DCMAKE_BUILD_TYPE=Release \
      -DUSE_DESKTOP=OFF \
      -DCM0_SDK_ROOT=/ \
      -DCM0_MULTIARCH=aarch64-linux-gnu \
      -DCM0_ALLOW_FETCH_DEPS=OFF
  cmake --build build/cm0-native -j"$(nproc)"
  cd build/cm0-native && cpack -G DEB
'
