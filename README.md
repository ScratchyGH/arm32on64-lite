# arm32on64-lite

A small copy of the runtime of [arm32on64](https://github.com/kanggu12/arm32on64) by kanggu12, which runs 32-bit ARM Android code inside a 64-bit process. [ApkVR](https://github.com/ScratchyGH/apkvr) uses it for 32-bit Quest games.

| | arm32on64 0.5.0 parts | lite |
|:--|--:|--:|
| `libarm32.so` | 4,345 KB | 1,698 KB |
| 32-bit system libraries | 2,334 KB | 1,807 KB |

`libarm32.so` here also has the Vulkan bridge, which the original does not.

## What is reworked

- **Vulkan calls.** One caller reads tables that `tools/gen_vk.py` makes from `vk.xml`: 527 calls and 705 structs in about 50 KB. Generated code for each of them took over 500 KB.
- **OpenGL calls.** 1,025 functions share 122 call shapes.
- **Java calls.** The 90 JNI call functions are one, and arguments no longer go through the heap.
- **Instruction decoder.** `tools/gen_decode.py` picks the bits that tell instructions apart best and writes an index. Finding an ARM instruction used to try up to 470 patterns one by one, now it tries one or two.
- **Translator.** Debug checks that ran on every translated block are gone, the operation table is constant data, and the 192 operations that 32-bit code can never use are left out. Together with the decoder the first half of translation is about 1.6 times as fast (measured on a PC over libc, libm, libc++ and three game libraries, with the same output).
- **Build.** Exception tables only where something can be caught, identical functions folded, packed relocations.

## Removed

The packer and its Java part, the settings screen and saved settings, the on-screen display, picture filters and scaling, frame pacing and frame rate control, the Unity frame rate patch, controller remapping, statistics, report files, the x86-64 host, the command line runner and the tests.

## Build

Linux with CMake, Ninja, Python 3, Boost headers, Android NDK r30 and a checkout of [Vulkan-Headers](https://github.com/KhronosGroup/Vulkan-Headers).

`NDK=/path/to/ndk VULKAN=/path/to/Vulkan-Headers sh build.sh`

The result is in `out/lib`: `libarm32.so`, the proxy that stands in for each 32-bit library, and the Vulkan and OpenGL ES libraries the 32-bit code sees. The other system libraries (`libc.so`, `linker` and so on) come from the arm32on64 0.5.0 release, with their debug symbols stripped. Needs Android 9 or newer.

`patches/dynarmic` holds arm32on64's changes to Dynarmic without the parts for other processors, `patches/lite.patch` the ones made here.

## Licence

MIT, the same as arm32on64. See [LICENSE](LICENSE) and [NOTICES.txt](NOTICES.txt).
