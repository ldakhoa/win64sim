#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Cross-link freestanding Mach-O executables on Linux without an Apple SDK.
set -euo pipefail
out=${1:-build-guests}
mkdir -p "$out"
for src in tests/guest/*.s tests/guest/*.c; do
    name=$(basename "${src%.*}")
    flags=(-nostdinc)
    if [[ $src == *.c ]]; then
        flags=(-O1 -ffreestanding -fno-stack-protector -nostdinc -Wall -Wextra -Werror)
    fi
    "${CLANG:-clang}" -target arm64-apple-ios17.0-simulator "${flags[@]}" -c "$src" -o "$out/$name.o"
    "${LD64:-ld64.lld}" -arch arm64 -platform_version ios-simulator 17.0 17.0 \
        -no_uuid -no_adhoc_codesign -no_fixup_chains -e _main \
        "$out/$name.o" -o "$out/$name.macho"
    file "$out/$name.macho"
done

# Build the dynamic cases in a scratch directory. Only final Mach-Os go
# into the manifest. Each dependency has a real two-level install name.
obj="$out/objects"
mkdir -p "$obj" "$out/usr/lib" "$out/alternate"
compile() {
    "${CLANG:-clang}" -target arm64-apple-ios17.0-simulator -O1 -ffreestanding \
        -fno-stack-protector -fno-builtin -nostdinc -Wall -Wextra -Werror -c "$@"
}
link() {
    "${LD64:-ld64.lld}" -arch arm64 -platform_version ios-simulator 17.0 17.0 \
        -no_uuid -no_adhoc_codesign "$@"
}
for unit in prepare paths bind initializers process leaf calc linked dynjob; do
    compile "tests/dyld/$unit.c" -o "$obj/$unit.o"
done
compile -DBIAS=32 tests/dyld/leaf.c -o "$obj/other.o"
compile -Dmain=run_job tests/guest/job.c -o "$obj/job.o"
compile tests/dyld/readonly.s -o "$obj/readonly.o"
linker_objects=("$obj/prepare.o" "$obj/paths.o" "$obj/bind.o" "$obj/initializers.o" "$obj/process.o")
link -no_fixup_chains -e _prepare -headerpad 0x140 "${linker_objects[@]}" -o "$obj/prepare"
python3 tests/dyld/linker.py "$obj/prepare" "$out/usr/lib/dyld_sim"
link -fixup_chains -dylib -install_name @loader_path/libleaf.dylib \
    "$obj/leaf.o" -o "$out/libleaf.dylib"
link -fixup_chains -dylib -install_name @loader_path/libleaf.dylib \
    "$obj/other.o" -o "$out/alternate/libleaf.dylib"
link -fixup_chains -dylib -install_name @loader_path/libcalc.dylib \
    "$obj/calc.o" "$out/libleaf.dylib" -o "$out/libcalc.dylib"
link -fixup_chains -e _main "$obj/linked.o" "$out/libcalc.dylib" "$out/libleaf.dylib" -o "$out/linked.macho"
link -fixup_chains -e _main "$obj/readonly.o" "$out/libleaf.dylib" -o "$out/readonly.macho"
link -fixup_chains -e _main "$obj/dynjob.o" "$obj/job.o" "$out/libcalc.dylib" -o "$out/dynjob.macho"

# Startup graph. The loader's own rpaths precede the executable's list.
# Shared/libmiddle is the fallback for Modules/Parts/libmiddle.
mkdir -p "$out/Modules/Parts" "$out/Shared" "$out/Optional"
for unit in base top option startup; do
    compile "tests/startup/$unit.c" -o "$obj/$unit.o"
done
compile -DOLD_BASE tests/startup/base.c -o "$obj/old.o"
compile -DROUTE=10 tests/startup/middle.c -o "$obj/local.o"
compile -DROUTE=20 tests/startup/middle.c -o "$obj/fallback.o"
compile -DAS_JOB tests/startup/startup.c -o "$obj/startjob.o"
compile tests/startup/early.s -o "$obj/early.o"
base="$out/Shared/libbase.dylib"
middle="$out/Modules/Parts/libmiddle.dylib"
top="$out/Modules/libtop.dylib"
option="$out/Optional/liboption.dylib"
link -fixup_chains -dylib -install_name @rpath/libbase.dylib "$obj/base.o" -o "$base"
link -fixup_chains -dylib -install_name @rpath/libbase.dylib "$obj/old.o" -o "$out/alternate/libbase.dylib"
link -fixup_chains -dylib -install_name @rpath/libmiddle.dylib "$obj/local.o" "$base" -o "$middle"
link -fixup_chains -dylib -install_name @rpath/libmiddle.dylib \
    "$obj/fallback.o" "$base" -o "$out/Shared/libmiddle.dylib"
link -fixup_chains -dylib -install_name @executable_path/Modules/libtop.dylib \
    -rpath @loader_path/Absent -rpath @loader_path/Parts \
    "$obj/top.o" "$middle" "$base" -o "$obj/top.dylib"
python3 tests/startup/pointers.py "$obj/top.dylib" "$top"
link -fixup_chains -dylib -install_name @executable_path/Optional/liboption.dylib \
    "$obj/option.o" "$base" -o "$option"
link_startup() {
    local image=$1
    shift
    link -fixup_chains -e _main -rpath @executable_path/Missing -rpath @executable_path/Shared \
        "$@" "$top" "$base" -weak_library "$option" -o "$out/$image.macho"
}
link_startup startup "$obj/startup.o"
link_startup startjob "$obj/startjob.o" "$obj/job.o"
link -fixup_chains -e _main "$obj/early.o" "$out/libleaf.dylib" -o "$out/early.macho"

# The single system install name is a real ARM64 export trie over SVC/RET
# pairs. No Apple binaries, SDK or host-side symbol lookup are involved.
mkdir -p "$out/usr/lib/system"
kernel="$out/usr/lib/system/libsystem_kernel.dylib"
compile tests/runtime/kernel.S -o "$obj/kernel.o"
link -fixup_chains -dylib -install_name /usr/lib/system/libsystem_kernel.dylib \
    "$obj/kernel.o" -o "$kernel"
compile tests/runtime/runtime.c -o "$obj/runtime.o"
compile -DAS_JOB tests/runtime/runtime.c -o "$obj/runtimejob.o"
compile tests/runtime/vm.c -o "$obj/guestvm.o"
link -fixup_chains -e _main "$obj/runtime.o" "$kernel" "$out/libcalc.dylib" -o "$out/runtime.macho"
link -fixup_chains -e _main "$obj/runtimejob.o" "$obj/job.o" "$kernel" "$out/libcalc.dylib" \
    -o "$out/runtimejob.macho"
link -fixup_chains -e _main "$obj/guestvm.o" "$kernel" -o "$out/guestvm.macho"
fault=0
for name in vmreadonly vmreleased inforeadonly badthunk; do
    fault=$((fault + 1))
    compile -DFAULT="$fault" tests/runtime/fault.c -o "$obj/$name.o"
    link -fixup_chains -e _main "$obj/$name.o" "$kernel" -o "$out/$name.macho"
done
compile tests/runtime/check.c -o "$obj/check.o"
link -no_fixup_chains -e _check_prepare -headerpad 0x140 \
    "$obj/check.o" "${linker_objects[@]}" -o "$obj/check"
python3 tests/dyld/linker.py "$obj/check" "$out/alternate/dyld_sim"

# Two independent ARM64 libraries. Thread lifecycle, synchronization
# and memory primitives call the host. TSD lookups execute directly on the guest.
platform="$out/usr/lib/system/libsystem_platform.dylib"
pthread="$out/usr/lib/system/libsystem_pthread.dylib"
compile -DBUILD_PLATFORM tests/threads/system.S -o "$obj/platform.o"
compile tests/threads/system.S -o "$obj/pthread.o"
link -fixup_chains -dylib -install_name /usr/lib/system/libsystem_platform.dylib \
    "$obj/platform.o" -o "$platform"
link -fixup_chains -dylib -install_name /usr/lib/system/libsystem_pthread.dylib \
    "$obj/pthread.o" -o "$pthread"
thread_program() {
    local name=$1
    shift
    compile "$@" -o "$obj/$name.o"
    link -fixup_chains -e _main "$obj/$name.o" "$kernel" "$platform" "$pthread" -o "$out/$name.macho"
}
thread_program identity tests/threads/identity.c
for name in concurrent threadrpc threadfault; do
    thread_program "$name" "tests/threads/$name.c"
done
fault=0
for name in tsdreadonly keysite badmove badfill; do
    fault=$((fault + 1))
    thread_program "$name" -DFAULT="$fault" tests/threads/fault.c
done

# Two distinct demand-launched ARM64 jobs in one device namespace.
compile -DDEVICE tests/guest/manager.c -o "$obj/devicemanager.o"
compile tests/device/client.c -o "$obj/deviceclient.o"
compile tests/device/service.c -o "$obj/echojob.o"
compile -DSCALE_SERVICE tests/device/service.c -o "$obj/scalejob.o"
for name in devicemanager deviceclient echojob scalejob; do
    link -no_fixup_chains -e _main "$obj/$name.o" -o "$out/$name.macho"
done

# Both bundles have the same identifier but independently linked images.
for version in 1 2; do
    bundle="$out/Bundles/$version/Counter.app"
    mkdir -p "$bundle"
    sed "s/>VERSION</>$version</" tests/device/Info.plist.in > "$bundle/Info.plist"
    compile -DAPP_VERSION="$version" tests/device/app.c -o "$obj/counter$version.o"
    link -fixup_chains -e _main "$obj/counter$version.o" "$kernel" -o "$bundle/Counter"
done

# A writable and a constant self-rebase are resolved by this guest before
# the ordinary linker can make any library calls.
for variant in full gap; do
    mkdir -p "$out/Runtime/$variant/usr/lib"
    probe=0
    if [[ $variant == gap ]]; then probe=1; fi
    compile -DPROBE_GAP="$probe" tests/runtime/bootstrap.c -o "$obj/boot-$variant.o"
    link -fixup_chains -e _bootstrap -headerpad 0x140 "$obj/boot-$variant.o" \
        "${linker_objects[@]}" -o "$obj/dyld-$variant"
    python3 tests/dyld/linker.py "$obj/dyld-$variant" "$out/Runtime/$variant/usr/lib/dyld_sim" --rebase
done

console="$out/Runtime/full"
mkdir -p "$console/usr/lib/system"
cp "$out/runtime.macho" "$console/console.macho"
cp "$out/libcalc.dylib" "$out/libleaf.dylib" "$console/"
cp "$kernel" "$console/usr/lib/system/"

# A four-process boot path. Each program uses the self-rebasing linker
# and calls the kernel library before entering the bootstrap protocol.
compile -DDEVICE -DRUNTIME tests/guest/manager.c -o "$obj/launch.o"
compile tests/device/home.c -o "$obj/home.o"
compile tests/device/pulse.c -o "$obj/echo.o"
compile -DSCALE_SERVICE tests/device/pulse.c -o "$obj/scale.o"
for name in launch home echo scale; do
    link -fixup_chains -e _main "$obj/$name.o" "$kernel" -o "$console/$name.macho"
done

# Build a disposable cache from fixture images, never from an Apple SDK.
cache="$out/Cached"
mkdir -p "$cache/usr/lib" "$cache/System/Library/Caches/com.apple.dyld"
cp "$out/usr/lib/dyld_sim" "$cache/usr/lib/dyld_sim"
compile tests/cache/provider.c -o "$obj/first.o"
compile -DSECOND tests/cache/provider.c -o "$obj/second.o"
compile tests/cache/route.c -o "$obj/route.o"
compile tests/cache/main.c -o "$obj/cachemain.o"
for name in first second; do
    link -fixup_chains -dylib -install_name "@loader_path/lib$name.dylib" \
        "$obj/$name.o" -o "$obj/lib$name.dylib"
done
link -fixup_chains -dylib -install_name @loader_path/libroute.dylib \
    "$obj/route.o" "$obj/libfirst.dylib" "$obj/libsecond.dylib" -o "$obj/libroute.dylib"
link -fixup_chains -e _main "$obj/cachemain.o" "$obj/libroute.dylib" \
    "$kernel" "$platform" "$pthread" -o "$cache/cachemain.macho"
python3 tests/cache/pack.py "$out"

file "$out/usr/lib/dyld_sim" "$out/"*.dylib "$out/linked.macho" "$out/startup.macho"
(cd "$out" && sha256sum -- *.macho *.dylib alternate/*.dylib Modules/*.dylib Modules/Parts/*.dylib \
    Optional/*.dylib Shared/*.dylib usr/lib/dyld_sim alternate/dyld_sim usr/lib/system/*.dylib \
    Cached/cachemain.macho Cached/usr/lib/dyld_sim Runtime/{full,gap}/usr/lib/dyld_sim \
    Runtime/full/*.macho Runtime/full/*.dylib Runtime/full/usr/lib/system/libsystem_kernel.dylib \
    Cached/System/Library/Caches/com.apple.dyld/dyld_sim_shared_cache_arm64 \
    alternate/dyld_sim_shared_cache_arm64 Bundles/[12]/Counter.app/{Info.plist,Counter} > SHA256SUMS && cat SHA256SUMS)
