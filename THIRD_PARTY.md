# Third-party parts

- **ps3recomp** (MIT): `patches/ps3recomp.patch` changes it, and `port/CMakeLists.txt`, `main.cpp`, `stubs.cpp`, `cmake/` and `port_extension.*` started from its project template. Its licence:

  > MIT License
  > 
  > Copyright (c) 2026 Ned Heller / sp00nznet
  > 
  > Permission is hereby granted, free of charge, to any person obtaining a copy
  > of this software and associated documentation files (the "Software"), to deal
  > in the Software without restriction, including without limitation the rights
  > to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
  > copies of the Software, and to permit persons to whom the Software is
  > furnished to do so, subject to the following conditions:
  > 
  > The above copyright notice and this permission notice shall be included in all
  > copies or substantial portions of the Software.
  > 
  > THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
  > IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
  > FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
  > AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
  > LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
  > OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
  > SOFTWARE.

- **FidelityFX** (AMD, MIT): FSR 1 and FSR 3.1 headers inside the patch, licence in `libs/video/vulkan/post/LICENSE-FSR.txt`. The download has AMD's own `amd_fidelityfx_vk.dll`, unchanged.
- **SMAA** (MIT, Jorge Jimenez and others): inside the patch, licence in `libs/video/vulkan/post/LICENSE-SMAA.txt`.
- **miniz** (MIT): `port/miniz`. **stb** (public domain / MIT): `port/stb`. Licence texts are in the files.
- **Montserrat** font (SIL Open Font License 1.1): `launcher/fonts`, cut down to the letters that are used and given another name.
- **7-Zip's 7z reader** (Igor Pavlov, public domain): `launcher/7z`, unchanged, from https://github.com/ip7z/7zip.
- **RPCS3** (GPL-2.0, https://github.com/RPCS3/rpcs3) is not part of this project or its downloads. When the player says yes, the launcher gets the makers' own
  build from https://github.com/RPCS3/rpcs3-binaries-win and runs it once, as a separate program, to open the code of the player's own copy.
- `port/pshome_hello.h` has a public certificate (no private key) that Home expects from a lobby server.

## Extra parts in the download (Releases)

The `kit` folder has the tools that build the game on your own PC. All licence texts are in `kit/licenses`.

- **clang and lld** 18.1.8, from [llvm-mingw 20240619](https://github.com/mstorsjo/llvm-mingw/releases/tag/20240619) (Apache 2.0 with LLVM exception), unchanged.
- **Python** 3.12.7, from [python-build-standalone 20241016](https://github.com/astral-sh/python-build-standalone/releases/tag/20241016) (PSF licence), with unused parts left out.
- **mingw-w64** 11.0.1 headers and libraries (public domain and permissive licences), unchanged from the Ubuntu 24.04 package `mingw-w64-x86-64-dev`.
- **libstdc++, libgcc and their headers** 13.2.0 (GPL 3 with the GCC Runtime Library Exception), unchanged from the Ubuntu 24.04 package `gcc-mingw-w64-x86-64-posix`. Source: [launchpad.net/ubuntu/+source/gcc-mingw-w64](https://launchpad.net/ubuntu/+source/gcc-mingw-w64) and [ftp.gnu.org/gnu/gcc/gcc-13.2.0](https://ftp.gnu.org/gnu/gcc/gcc-13.2.0/).
- **glslang** (BSD and others) and **SPIRV-Tools** (Apache 2.0) by Khronos.
- **FFmpeg** 7.1.1 (LGPL 2.1 or later): `avcodec-61.dll` and `avutil-59.dll`, for the sound and video in Home. Built from https://github.com/FFmpeg/FFmpeg (tag `n7.1.1`) with `builder/ffmpeg.sh`; you can replace them with your own build.
