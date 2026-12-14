#!/bin/sh
# Builds Mesa for the Switch with its shader cache (tools/switch/mesa/psynx-shader-cache.patch) into
# build/mesa-switch/lib, which the Switch link searches before the toolchain's stock Mesa
# (tools/pipeline/arm64_audit.py). The result: shaders compiled once are kept on the SD card
# (runtime/d3d9/shader_store.c) and read back at every later start instead of compiled again.
#
# The Mesa is devkitPro's switch-mesa 20.1.0-5, the one in build/devkitpro, rebuilt from the same
# sources and patches (pinned below by the hashes of devkitPro's PKGBUILD) with the same options;
# without the project's patch it reproduces the stock libraries' objects and symbols exactly.
# Then the project's patch:
#   - the shader cache is built on Horizon, handing every item to the application's callbacks
#     (src/util/disk_cache.c) instead of the file cache, which needs mmap and flock;
#   - nouveau's translated programs (nv50_ir output) are kept in that cache too, so a cached
#     shader skips the GPU compiler entirely (nvc0_program.c);
#   - Mesa's own timespec_get is kept: newer newlib declares one without defining it.
#
# Needs: build/devkitpro (tools/switch/extract_toolchain.sh), python3 with venv, curl, xz, bison,
# flex, pkg-config. Meson 0.56, ninja and mako go into a virtual environment here (newer meson
# versions are not tested with Mesa 20.1). About 5 minutes. Run from anywhere:
#     sh tools/switch/build_mesa.sh
set -eu
ROOT=$(CDPATH= cd -- "$(dirname -- "$0")/../.." && pwd)
DKP="$ROOT/build/devkitpro"
WORK="$ROOT/build/mesa-switch-work"
OUT="$ROOT/build/mesa-switch"
[ -x "$DKP/devkitA64/bin/aarch64-none-elf-gcc" ] || { echo "no toolchain in $DKP: run tools/switch/extract_toolchain.sh" >&2; exit 1; }

MESA=mesa-20.1.0-rc3
MESA_URL=https://archive.mesa3d.org/older-versions/20.x/$MESA.tar.xz
MESA_SHA256=c90b75ea34302ebde9b81b87c5642fa864c40fe9c4ad34ce0793170c1413168d
DKP_URL=https://raw.githubusercontent.com/devkitPro/pacman-packages/master/switch/mesa
PATCHES="switch-mesa-20.1.0-5.patch:950f93d3e5b6ae9c5a42c2918623fe9a80d7ee398d92d2e73abec86b62d75916
gl_XML.py.patch:a9bc326195b3fe29709e079466a8b2162a2ac9409f694eaad5494490155e2dd4
glX_XML.py.patch:1475defcdf8600690eaddeee28d8f01310635c1273fb541f668e8789714d36ca"

mkdir -p "$WORK/downloads"
fetch() { # name url sha256
    if [ ! -f "$WORK/downloads/$1" ] || ! echo "$3  $WORK/downloads/$1" | sha256sum -c --status; then
        curl -sSLf -o "$WORK/downloads/$1" "$2"
    fi
    echo "$3  $WORK/downloads/$1" | sha256sum -c --status || { echo "$1: wrong sha256" >&2; exit 1; }
}
fetch "$MESA.tar.xz" "$MESA_URL" "$MESA_SHA256"
for entry in $PATCHES; do fetch "${entry%%:*}" "$DKP_URL/${entry%%:*}" "${entry#*:}"; done

if [ ! -x "$WORK/venv/bin/meson" ]; then
    python3 -m venv "$WORK/venv"
    "$WORK/venv/bin/pip" install -q "meson==0.56.2" ninja mako setuptools
fi

rm -rf "$WORK/src" "$WORK/build" "$WORK/install"
mkdir -p "$WORK/src"
tar -C "$WORK/src" -xf "$WORK/downloads/$MESA.tar.xz"
cd "$WORK/src/$MESA"
for entry in $PATCHES; do patch -p1 -s -i "$WORK/downloads/${entry%%:*}"; done
patch -p1 -s -i "$ROOT/tools/switch/mesa/psynx-shader-cache.patch"

# devkitPro's meson cross file for the Switch (dkp-meson-scripts), with the toolchain's flags.
# Its .pc files name /opt/devkitpro: a sysroot link maps that onto build/devkitpro.
PL="$DKP/portlibs/switch"
mkdir -p "$WORK/sysroot/opt"
[ -e "$WORK/sysroot/opt/devkitpro" ] || ln -s "$DKP" "$WORK/sysroot/opt/devkitpro"
cat > "$WORK/pkg-config" <<EOF
#!/bin/sh
PKG_CONFIG_LIBDIR=$PL/lib/pkgconfig PKG_CONFIG_PATH= PKG_CONFIG_SYSROOT_DIR=$WORK/sysroot exec pkg-config --static "\$@"
EOF
chmod +x "$WORK/pkg-config"
TP="$DKP/devkitA64/bin/aarch64-none-elf-"
ARCH="'-march=armv8-a+crc+crypto','-mtune=cortex-a57','-mtp=soft','-fPIC','-ftls-model=local-exec'"
CF="$ARCH,'-O2','-ffunction-sections','-fdata-sections','-D__SWITCH__','-I$PL/include','-isystem','$DKP/libnx/include'"
LF="$ARCH,'-L$PL/lib','-L$DKP/libnx/lib','-lnx'"
cat > "$WORK/cross.txt" <<EOF
[binaries]
c = '${TP}gcc'
cpp = '${TP}g++'
ar = '${TP}gcc-ar'
strip = '${TP}strip'
pkgconfig = '$WORK/pkg-config'

[built-in options]
c_args = [$CF]
c_link_args = [$LF]
cpp_args = [$CF]
cpp_link_args = [$LF]

[host_machine]
system = 'horizon'
cpu_family = 'aarch64'
cpu = 'cortex-a57'
endian = 'little'

[target_machine]
system = 'horizon'
cpu_family = 'aarch64'
cpu = 'cortex-a57'
endian = 'little'
EOF
PATH="$WORK/venv/bin:$PATH"
meson setup --buildtype=plain --cross-file="$WORK/cross.txt" --default-library=static \
    --prefix=/opt/devkitpro/portlibs/switch --libdir=lib "$WORK/build" -Db_ndebug=true > "$WORK/configure.log"
ninja -C "$WORK/build" > "$WORK/build.log"
DESTDIR="$WORK/install" ninja -C "$WORK/build" install > /dev/null

rm -rf "$OUT"
mkdir -p "$OUT/lib"
for library in libEGL.a libglapi.a libGLESv2.a libGLESv1_CM.a; do
    cp "$WORK/install/opt/devkitpro/portlibs/switch/lib/$library" "$OUT/lib/"
done
"${TP}nm" "$OUT/lib/libEGL.a" | grep -q " T disk_cache_switch_set_callbacks$" || { echo "built Mesa lacks the shader cache hook" >&2; exit 1; }
(cd "$OUT/lib" && sha256sum *.a > SHA256SUMS)
echo "Mesa with the shader cache in $OUT/lib:"
cat "$OUT/lib/SHA256SUMS"
