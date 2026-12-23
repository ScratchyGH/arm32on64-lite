#!/bin/sh
set -e
: "${NDK:?set NDK to Android NDK r30}" "${VULKAN:?set VULKAN to a Vulkan-Headers checkout}"
here=$(cd "$(dirname "$0")" && pwd)
out=${OUT:-$here/out}
gen=$out/gen
llvm=$NDK/toolchains/llvm/prebuilt/linux-x86_64
clang=$llvm/bin/armv7a-linux-androideabi21-clang
dynarmic=${DYNARMIC:-$out/dynarmic}
mkdir -p "$gen" "$out/lib" "$out/boost"
if [ ! -d "$dynarmic" ];then
git clone https://github.com/azahar-emu/dynarmic "$dynarmic"
git -C "$dynarmic" checkout -q a46601580d5512d324104f985b5f0209dc980ddc
git -C "$dynarmic" submodule update -q --init externals/mcl externals/oaknut externals/robin-map
for p in "$here"/patches/dynarmic/*.patch "$here"/patches/lite.patch;do git -C "$dynarmic" apply "$p";done
fi
cd "$here"
python3 tools/gen_gl.py "$llvm/sysroot/usr/include" "$gen"
python3 tools/gen_vk.py "$VULKAN/registry/vk.xml" "$gen"
python3 tools/gen_decode.py "$dynarmic/src/dynarmic/frontend/A32/decoder" "$gen"
python3 tools/gen_ops.py "$dynarmic/src/dynarmic" "$gen"
stubs(){ python3 tools/gen_stubs.py guest/$1.list $2 $3 "$gen/$4.S" "$gen/$4_numbers.h" $5 $6;}
stubs libEGL 0x100000 0x201000 egl kEgl_
stubs libandroid 0x102000 0x201100 android kAndroid_
stubs libOpenSLES 0x103000 0x201200 opensl kSl_
stubs libjnigraphics 0x104000 0x201300 jnigraphics kBitmap_
stubs libaaudio 0x105000 0x201400 aaudio kAudio_
stubs libmediandk 0x107000 0x204000 media kMedia_ "$gen/media_names.h"
lib(){ name=$1;shift;"$clang" -s -shared -nostdlib -fPIC -Os -Wl,--no-as-needed,--no-rosegment,-z,max-page-size=4096,--hash-style=sysv -Wl,-soname,$name.so -I"$gen" -o "$out/lib/libarm32s-$name.so" "$@";}
lib libvulkan "$gen/vk_stubs.S" guest/vulkan.c
lib libGLESv2 "$gen/gl_stubs.S"
lib libGLESv1_CM "$gen/gl1_stubs.S"
: > "$gen/empty.S"
lib libGLESv3 "$gen/empty.S" "$out/lib/libarm32s-libGLESv2.so"
ln -sfn "${BOOST:-/usr/include/boost}" "$out/boost/boost"
cmake -S . -B "$out/build" -G Ninja -DCMAKE_TOOLCHAIN_FILE="$NDK/build/cmake/android.toolchain.cmake" -DANDROID_ABI=arm64-v8a -DANDROID_PLATFORM=android-24 -DANDROID_STL=c++_static -DCMAKE_BUILD_TYPE=Release -DARM32ON64_VERSION=0.5.0-lite -DDYNARMIC_DIR="$dynarmic" -DVULKAN_HEADERS="$VULKAN/include" -DARM32_GEN_DIR="$gen" -DBOOST="$out/boost"
ninja -C "$out/build" arm32 arm32proxy
"$llvm/bin/llvm-strip" -o "$out/lib/libarm32.so" "$out/build/libarm32.so"
"$llvm/bin/llvm-strip" -o "$out/lib/proxy" "$out/build/libarm32proxy.so"
ls -l "$out/lib"
