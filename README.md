# arm32on64-lite

A cut-down copy of the runtime of [arm32on64](https://github.com/kanggu12/arm32on64) by kanggu12, which runs 32-bit ARM Android code inside a 64-bit process. [ApkVR](https://github.com/ScratchyGH/apkvr) uses it for 32-bit Quest games.

## Removed

The packer and its Java part, the settings screen and saved settings, the on-screen display, picture filters and scaling, frame pacing and frame rate control, the Unity frame rate patch, controller remapping, the x86-64 host, the command line runner, report files and the tests.

## Added

Vulkan. `tools/gen_vk.py` reads `vk.xml` and writes the calls that convert 32-bit Vulkan structs to 64-bit ones. `guest/vulkan.c` and `src/vk_bridge.cpp` hold the few parts done by hand: function lookup, mapped memory and allocation callbacks.

## Build

Linux with CMake, Ninja, Python 3, Boost headers, Android NDK r27 and a checkout of [Vulkan-Headers](https://github.com/KhronosGroup/Vulkan-Headers).

`NDK=/path/to/ndk VULKAN=/path/to/Vulkan-Headers sh build.sh`

The result is in `out/lib`: `libarm32.so`, the proxy that stands in for each 32-bit library, and the Vulkan and OpenGL ES libraries the 32-bit code sees. The other system libraries (`libc.so`, `linker` and so on) are taken unchanged from the arm32on64 0.5.0 release.

## Licence

MIT, the same as arm32on64. See [LICENSE](LICENSE) and [NOTICES.txt](NOTICES.txt). Dynarmic is downloaded at build time and patched with the files in `patches/dynarmic`.
