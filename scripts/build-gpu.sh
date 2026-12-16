#!/bin/bash
# SPDX-License-Identifier: GPL-3.0-or-later

# Builds the GPU path's three parts into build/gpu (the sources: scripts/gpu-sources.sh).
#   scripts/build-gpu.sh [lib] [bundle] [host] [record] [driver | shim]     (default: lib bundle host)
#
#   lib     reims-vgpu's host library for Android arm64, laid out as `cargo xtask dist` lays
#           one out on Linux: build/gpu/dist/lib/libreims_vgpu.so, bin/reims-vgpu-compile (the
#           shader compile helper the library starts beside its host's executable),
#           include/reims_vgpu.h, and bin/harness, the C API's test host. Needs rustup (the
#           working copy names its toolchain) with that toolchain's aarch64-linux-android
#           target; the first build takes a long while.
#   bundle  reims-vgpu's guest Metal bundle for iOS (arm64e), out of its tree:
#           build/gpu/bundle/reims-graphics.bundle. Needs the iOS SDK; the private IOGPU
#           framework, which the SDK lacks, is linked against gpu/bundle/compat's stub.
#   host    gpu-host (gpu/host), against the library: build/gpu/host/bin, with the library
#           and its helper beside it as they go to the device (the library is looked for in
#           ../lib, and beside the host, where an app's package has it).
#           ikernel --gpu-record reads: build/gpu/host/bin/record-device.
#   shim    libidroid_vulkan.so alone (with libadrenotools' hooks), in build/gpu/driver: what
#           gpu-host --adapt loads, without Turnip (the driver part builds it too).
#   driver  what gpu-host --driver takes, where the device's own driver is below metal2vulkan's
#           floor (Qualcomm's for the Adreno 740: no shaderInt64): Mesa's Turnip built for Android
#           on KGSL, libidroid_vulkan.so (gpu/host/vulkan_shim.c) and libadrenotools' hooks, in
#           build/gpu/driver, which build-apk.sh packs beside the host. Needs Meson, Python's mako,
#           packaging and pyyaml, flex, bison, glslangValidator and a compiler for this machine
#           (Mesa builds tools of its own with it), and CMake. TURNIP=FILE takes a
#           libvulkan_freedreno.so built elsewhere, with TURNIP_NOTICES=FILE, its notices (the
#           Mesa it was built from, and the copyright notices and terms of what is built into
#           it), which LICENSES.txt carries in place of those this build collects.
set -eu
. "$(dirname "$0")/../gpu/env.sh"
DIST=$GPU_OUT/dist
T=aarch64-linux-android

build_lib() {
    # The metal2vulkan working copy's directory name: reims-vgpu's patch series points Cargo
    # at ../metal2vulkan/crates/…, so a copy under any other name makes Cargo fall back to
    # the pinned git source and build the unpatched library. Nothing says so; the build
    # succeeds, the library installs, and the runtime then refuses a device the patch took.
    gpu_check_m2v
    (cd "$RVG" &&
        cargo rustc --release --target $T -p reims-vgpu-c --lib --crate-type cdylib \
            --no-default-features --features vulkan -- -C link-arg=-Wl,-soname,libreims_vgpu.so &&
        cargo build --release --target $T -p reims-vgpu-c -p reims-vgpu-vulkan \
            --no-default-features --features reims-vgpu-c/vulkan --bin reims-vgpu-compile)
    rm -rf "$DIST/include/kext"
    mkdir -p "$DIST/lib" "$DIST/bin" "$DIST/include/kext"
    cp "$RVG/target/$T/release/libreims_vgpu_c.so" "$DIST/lib/libreims_vgpu.so"
    cp "$RVG/target/$T/release/reims-vgpu-compile" "$DIST/bin/"
    cp "$RVG/crates/reims-vgpu-c/include/reims_vgpu.h" "$DIST/include/"
    cp "$RVG/crates/reims-vgpu-graphics/include"/*.h "$DIST/include/"
    cp "$RVG/guest/kext/src"/*.hpp "$DIST/include/kext/"
    "$CC_aarch64_linux_android" -std=c11 -Wall -Wextra -Werror -pedantic -I "$DIST/include" \
        "$RVG/crates/reims-vgpu-c/tests/c/harness.c" -L "$DIST/lib" -lreims_vgpu \
        -Wl,-rpath,'$ORIGIN/../lib' -o "$DIST/bin/harness"
    echo "built $DIST"
}

build_bundle() {
    local SRC=$RVG/guest/bundle OUT=$GPU_OUT/bundle COMPAT=$REPO/gpu/bundle/compat
    local SDK MIN=${IOS_MIN:-27.0} JOBS=${JOBS:-10} OBJ=$GPU_OUT/bundle/obj
    SDK=$(xcrun --sdk iphoneos --show-sdk-path)
    mkdir -p "$OBJ"
    local COMMON="-arch arm64e -isysroot $SDK -miphoneos-version-min=$MIN -std=c++17 -Os -Wall -Wextra -Werror \
      -Wno-unused-parameter -I $COMPAT -I $SRC/src -I $RVG/crates/reims-vgpu-graphics/include"
    local OBJC="-fobjc-arc -Wno-unguarded-availability-new -Wno-deprecated-declarations \
      -Wno-objc-protocol-method-implementation -include $COMPAT/RgfxIOSPrefix.h \
      -Wno-protocol -Wno-incomplete-implementation -Wno-objc-protocol-property-synthesis"
    local CORE="RgfxObjectModel RgfxCaps RgfxRingWriter RgfxSerializer RgfxEncoder RgfxWireLayout RgfxRegion
      RgfxReplyReader RgfxLibraryKey RgfxCompletionThread RgfxFunctionConstants RgfxBinaryArchiveFile
      RgfxAirArguments RgfxKnownPipelines RgfxSlabs RgfxIcbSlotTable RgfxLibraryStream
      RgfxMetallibWriter RgfxGLLowering RgfxClMode RgfxLog RgfxFilePages RgfxMemoryShadow RgfxFiles
      RgfxVideoDriver RgfxVideoH264 RgfxVideoH265"
    compile() { # source, extra flags
        local src=$1 name
        name=$(basename "${src%.*}")
        # shellcheck disable=SC2086
        if xcrun clang++ $COMMON $2 -ferror-limit=0 -c "$src" -o "$OBJ/$name.o" > "$OBJ/$name.log" 2>&1; then
            echo "ok $name"
        else
            echo "FAIL $name $(grep -c ' error: ' "$OBJ/$name.log")"
        fi
    }
    rm -f "$OBJ"/*.o
    : > "$OBJ/status.txt"
    local running=0 name src
    for name in $CORE; do
        compile "$SRC/src/$name.cpp" "" >> "$OBJ/status.txt" &
        running=$((running + 1)); [ "$running" -lt "$JOBS" ] || { wait; running=0; }
    done
    for src in "$SRC"/src/*.mm; do
        compile "$src" "$OBJC" >> "$OBJ/status.txt" &
        running=$((running + 1)); [ "$running" -lt "$JOBS" ] || { wait; running=0; }
    done
    wait
    sort "$OBJ/status.txt" | grep FAIL || true
    echo "compiled: $(grep -c '^ok' "$OBJ/status.txt") ok, $(grep -c '^FAIL' "$OBJ/status.txt" || true) failed (logs in $OBJ)"
    ! grep -q '^FAIL' "$OBJ/status.txt" || exit 1

    # IOGPU, private (no SDK has it): the device class's superclass is a link-time
    # dependency, bound two-level so dyld loads IOGPU with the bundle; compat's stub names it.
    local B=$OUT/reims-graphics.bundle WIRE
    rm -rf "$B"; mkdir -p "$B"
    xcrun clang++ -arch arm64e -isysroot "$SDK" -miphoneos-version-min="$MIN" -fobjc-arc \
        -Wl,-objc_stubs_small -bundle -undefined dynamic_lookup \
        -framework Metal -framework Foundation -framework IOKit -framework IOSurface \
        -F "$COMPAT" -framework IOGPU "$OBJ"/*.o -o "$B/reims-graphics"
    WIRE=$(sed -n 's/^#define RGFX_VERSION \([0-9][0-9]*\)$/\1/p' \
        "$RVG/crates/reims-vgpu-graphics/include/reims_graphics_wire.h")
    # iOS bundles are flat: the plist and the executable side by side.
    sed -e 's/MacOSX/iPhoneOS/' "$SRC/Info.plist" > "$B/Info.plist"
    : > "$B/wire-version-$WIRE"
    codesign --force --sign - "$B"
    echo "built $B (wire $WIRE)"
}

build_host() {
    local H=$GPU_OUT/host
    local wire_inc=$DIST/include kext_inc=$DIST/include/kext
    if [ -d "$RVG/crates/reims-vgpu-graphics/include" ]; then
        wire_inc=$RVG/crates/reims-vgpu-graphics/include
    fi
    if [ -d "$RVG/guest/kext/src" ]; then
        kext_inc=$RVG/guest/kext/src
    fi
    mkdir -p "$H/bin" "$H/lib"
    cp "$DIST/lib/libreims_vgpu.so" "$H/lib/"
    cp "$DIST/bin/reims-vgpu-compile" "$H/bin/"
    "$CXX_aarch64_linux_android" -std=c++17 -O2 -g -Wall -Wextra -Werror -Wno-unused-parameter \
        -I "$wire_inc" -I "$DIST/include" -I "$kext_inc" \
        -I "$REPO/kernel" "$REPO/gpu/host/gpu-host.cpp" -o "$H/bin/gpu-host" \
        -L "$DIST/lib" -lreims_vgpu -lmediandk -lnativewindow -landroid -static-libstdc++ \
        -Wl,-rpath,'$ORIGIN/../lib:$ORIGIN'
    echo "built $H/bin/gpu-host"
}


# Runs a command with its output in a log of its own, and that log's end on the terminal where it
# fails: a CI run shows why, the log keeps the rest.
logged() {
    local log=$1
    shift
    "$@" > "$log" 2>&1 || {
        tail -n 60 "$log"
        echo "build-gpu.sh: failed: $1 (the whole output: $log)" >&2
        return 1
    }
}


[ $# -gt 0 ] || set -- lib bundle host
for part in "$@"; do
    case "$part" in
        lib) build_lib ;;
        bundle) build_bundle ;;
        host) build_host ;;
    esac
done

