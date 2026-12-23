#!/bin/sh
set -e
: "${NDK:?set NDK to Android NDK r27}" "${VULKAN:?set VULKAN to a Vulkan-Headers checkout}"
here=$(cd "$(dirname "$0")" && pwd)
out=${OUT:-$here/out}
gen=$out/gen
llvm=$NDK/toolchains/llvm/prebuilt/linux-x86_64
clang=$llvm/bin/armv7a-linux-androideabi21-clang
dynarmic=${DYNARMIC:-$out/dynarmic}
mkdir -p "$gen" "$out/lib" "$out/boost"
if [ ! -d "$dynarmic" ];then
git clone --recursive https://github.com/azahar-emu/dynarmic "$dynarmic"
git -C "$dynarmic" checkout -q a46601580d5512d324104f985b5f0209dc980ddc
git -C "$dynarmic" submodule update -q --init --recursive
for p in "$here"/patches/dynarmic/*.patch;do git -C "$dynarmic" apply "$p";done
fi
cd "$here"
python3 tools/gen_gl.py "$llvm/sysroot/usr/include" "$gen"
python3 tools/gen_vk.py "$VULKAN/registry/vk.xml" "$gen"
stubs(){ python3 tools/gen_stubs.py guest/$1.list $2 $3 "$gen/$4.S" "$gen/$4_numbers.h" $5 $6;}
stubs libEGL 0x100000 0x201000 egl kEgl_
stubs libandroid 0x102000 0x201100 android kAndroid_
stubs libOpenSLES 0x103000 0x201200 opensl kSl_
stubs libjnigraphics 0x104000 0x201300 jnigraphics kBitmap_
stubs libaaudio 0x105000 0x201400 aaudio kAudio_
stubs libmediandk 0x107000 0x204000 media kMedia_ "$gen/media_names.h"
"$clang" -s -shared -nostdlib -fPIC -O2 -Wl,-soname,libvulkan.so -Wl,--no-undefined -I"$gen" -o "$out/lib/libarm32s-libvulkan.so" "$gen/vk_stubs.S" guest/vulkan.c
for v in 2 3;do "$clang" -s -shared -nostdlib -Wl,-soname,libGLESv$v.so -o "$out/lib/libarm32s-libGLESv$v.so" "$gen/gl_stubs.S";done
ln -sfn "${BOOST:-/usr/include/boost}" "$out/boost/boost"
cmake -S . -B "$out/build" -G Ninja -DCMAKE_TOOLCHAIN_FILE="$NDK/build/cmake/android.toolchain.cmake" -DANDROID_ABI=arm64-v8a -DANDROID_PLATFORM=android-24 -DANDROID_STL=c++_static -DCMAKE_BUILD_TYPE=Release -DARM32ON64_VERSION=0.5.0-lite -DDYNARMIC_DIR="$dynarmic" -DVULKAN_HEADERS="$VULKAN/include" -DARM32_GEN_DIR="$gen" -DBoost_INCLUDE_DIR="$out/boost" -DCMAKE_FIND_ROOT_PATH_MODE_INCLUDE=BOTH -DCMAKE_FIND_ROOT_PATH_MODE_PACKAGE=BOTH
ninja -C "$out/build" arm32 arm32proxy
"$llvm/bin/llvm-strip" -o "$out/lib/libarm32.so" "$out/build/libarm32.so"
"$llvm/bin/llvm-strip" -o "$out/lib/proxy" "$out/build/libarm32proxy.so"
ls -l "$out/lib"
