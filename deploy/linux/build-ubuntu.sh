#!/usr/bin/env bash
# Builds the reproducible SixM Linux x64 server package (Ubuntu 24.04, GCC 13):
#   sixm-linux-x64-<sixm-commit>.tar.gz and its .sha256
# It contains sixm-server, sixm-directory, sixm-client, the MSix scripting/server/gameplay
# libraries, the sample server data, install.sh, the systemd units, BUILDINFO and SHA256SUMS.
#
# Reproducible: the sources are the given git commits (exported with git archive, so the
# working tree, uncommitted files and Windows line endings never get in), vcpkg is pinned to
# MSix's baseline, build paths are stripped from the binaries, and the archive is written with
# fixed order, owners and timestamps (SOURCE_DATE_EPOCH = the SixM commit time). The same
# commits on the same Ubuntu 24.04 toolchain give the same archive checksum.
#
# Prerequisites, once:
#   sudo apt install build-essential cmake ninja-build git curl zip unzip tar pkg-config libssl-dev
#
# Usage: build-ubuntu.sh <msix-repo> <sixm-repo> [work-dir]
#   MSIX_REF / SIXM_REF   commits to build (default HEAD of each repository)
#   SKIP_TESTS=1          skip the Linux test suite (not recommended)
#   JOBS=6                parallel compiles (default: every core)
set -euo pipefail
MSIX_REPO=$(realpath "$1") SIXM_REPO=$(realpath "$2") WORK=${3:-$HOME/sixm-linux}
VCPKG_ROOT=${VCPKG_ROOT:-$HOME/vcpkg}
BASELINE=085a2c3559229d0f0828d8eabc5d8acecefef2ba # MSix vcpkg.json builtin-baseline
JOBS=${JOBS:-$(nproc)}
git_() { git -c safe.directory='*' "$@"; }

for tool in g++ cmake ninja git curl zip unzip pkg-config tar gzip sha256sum; do
    command -v $tool > /dev/null || { echo "missing $tool: see the prerequisites at the top of $0"; exit 1; }
done
[ -f /usr/include/openssl/evp.h ] || { echo "missing libssl-dev: see the prerequisites at the top of $0"; exit 1; }
. /etc/os-release
[ "$ID $VERSION_ID" = "ubuntu 24.04" ] || echo "warning: built on $PRETTY_NAME; the package targets Ubuntu 24.04"

MSIX_COMMIT=$(git_ -C "$MSIX_REPO" rev-parse "${MSIX_REF:-HEAD}^{commit}")
SIXM_COMMIT=$(git_ -C "$SIXM_REPO" rev-parse "${SIXM_REF:-HEAD}^{commit}")
export SOURCE_DATE_EPOCH=$(git_ -C "$SIXM_REPO" log -1 --format=%ct "$SIXM_COMMIT")
NAME=sixm-linux-x64-${SIXM_COMMIT:0:7}
echo "== sources: MSix ${MSIX_COMMIT:0:7}, SixM ${SIXM_COMMIT:0:7}"
rm -rf "$WORK/src" && mkdir -p "$WORK/src/msix" "$WORK/src/sixm"
git_ -C "$MSIX_REPO" archive "$MSIX_COMMIT" | tar -x -C "$WORK/src/msix"
git_ -C "$SIXM_REPO" archive "$SIXM_COMMIT" | tar -x -C "$WORK/src/sixm"

echo "== vcpkg ($BASELINE)"
if [ ! -x "$VCPKG_ROOT/vcpkg" ]; then
    git clone https://github.com/microsoft/vcpkg.git "$VCPKG_ROOT"
    git -C "$VCPKG_ROOT" checkout -q $BASELINE
    "$VCPKG_ROOT/bootstrap-vcpkg.sh" -disableMetrics
fi
[ "$(git_ -C "$VCPKG_ROOT" rev-parse HEAD)" = $BASELINE ] || { echo "$VCPKG_ROOT is not at $BASELINE"; exit 1; }

# Build paths never reach the binaries: none in debug or __FILE__ strings, and no build-tree
# RPATH (it holds the work path, and rewriting it at install leaves a path-dependent size).
MAP="-ffile-prefix-map=$WORK=/build -ffile-prefix-map=$VCPKG_ROOT=/vcpkg"
RPATH=(-DCMAKE_BUILD_WITH_INSTALL_RPATH=ON "-DCMAKE_INSTALL_RPATH=\$ORIGIN")

echo "== MSix scripting, server and gameplay libraries (Lua 5.4.8, toml++ 3.5.1, SQLite 3.54.1)"
rm -rf "$WORK/msix-build" "$WORK/msix-sdk"
cmake -S "$WORK/src/msix" -B "$WORK/msix-build" -G Ninja -DCMAKE_BUILD_TYPE=Release \
    -DCMAKE_TOOLCHAIN_FILE="$VCPKG_ROOT/scripts/buildsystems/vcpkg.cmake" \
    -DVCPKG_TARGET_TRIPLET=x64-linux -DVCPKG_MANIFEST_NO_DEFAULT_FEATURES=ON \
    -DVCPKG_INSTALLED_DIR="$WORK/vcpkg_installed" -DMSIX_BUILD_TESTS=${MSIX_TESTS:-OFF} \
    -DCMAKE_CXX_FLAGS="$MAP" -DCMAKE_C_FLAGS="$MAP" "${RPATH[@]}" > "$WORK/msix-configure.log"
cmake --build "$WORK/msix-build" -j "$JOBS"
for c in scripting server gameplay; do
    cmake --install "$WORK/msix-build" --component $c --prefix "$WORK/msix-sdk" > /dev/null
done

echo "== SixM server, directory and client"
rm -rf "$WORK/sixm-build"
cmake -S "$WORK/src/sixm" -B "$WORK/sixm-build" -G Ninja -DCMAKE_BUILD_TYPE=Release \
    -DSIXM_WITH_GAMEPLAY=ON -DCMAKE_PREFIX_PATH="$WORK/msix-sdk" -DCMAKE_CXX_FLAGS="$MAP" "${RPATH[@]}" > "$WORK/sixm-configure.log"
cmake --build "$WORK/sixm-build" -j "$JOBS"
if [ "${SKIP_TESTS:-0}" != 1 ]; then
    # some tests measure speed: on a busy machine one may need a second try
    (cd "$WORK/sixm-build" && ctest --output-on-failure --repeat until-pass:2)
fi

echo "== package"
STAGE="$WORK/stage/$NAME"
rm -rf "$WORK/stage" && mkdir -p "$STAGE"
for c in dedicated directory mock; do
    cmake --install "$WORK/sixm-build" --component $c --prefix "$STAGE" > /dev/null
done
cp "$WORK/src/sixm"/deploy/linux/{install.sh,sixm-server.service,sixm-directory.service} "$STAGE/"
cp "$WORK/src/sixm/docs/LINUX.md" "$STAGE/README.md"
chmod 755 "$STAGE/install.sh"
{
    echo "package      $NAME"
    echo "sixm         $SIXM_COMMIT"
    echo "msix         $MSIX_COMMIT"
    echo "vcpkg        $BASELINE"
    echo "built-on     $PRETTY_NAME"
    echo "compiler     $(g++ --version | head -1)"
    echo "cmake        $(cmake --version | head -1)"
    echo "openssl-dev  $(dpkg-query -W -f='${Version}' libssl-dev 2>/dev/null)"
    echo "runtime      Ubuntu 24.04 x64: libc6 libstdc++6 libgcc-s1 libssl3t64"
} > "$STAGE/BUILDINFO"
(cd "$STAGE" && find . -type f ! -name SHA256SUMS | LC_ALL=C sort | xargs sha256sum > SHA256SUMS)
find "$STAGE" -exec touch -h -d "@$SOURCE_DATE_EPOCH" {} +
tar -C "$WORK/stage" --sort=name --mtime="@$SOURCE_DATE_EPOCH" --owner=0 --group=0 --numeric-owner \
    --format=gnu -cf - "$NAME" | gzip -n -9 > "$WORK/$NAME.tar.gz"
(cd "$WORK" && sha256sum "$NAME.tar.gz" > "$NAME.tar.gz.sha256")
echo "built $WORK/$NAME.tar.gz"
cat "$WORK/$NAME.tar.gz.sha256"
