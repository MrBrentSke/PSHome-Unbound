#!/bin/bash
# make_kit.sh <out dir>: puts together the kit that build_game.py needs on a player's Windows PC.
# Contents: the lifter (ps3recomp), Python and clang for Windows, headers, system libraries, and our own code compiled
# (BUILD: a Windows build of this port, see README). Nothing of the game: check_kit.py looks for that.
set -e
K=$1; HERE=$(cd "$(dirname "$0")" && pwd); P=${PSHOME:?folder with ps3recomp, buildwin and dep}; DL=${DL:?folder with python and llvm-mingw for Windows}
B=${BUILD:-$P/buildwin}; CE=$P/ps3recomp; G=/usr/lib/gcc/x86_64-w64-mingw32; M=/usr/x86_64-w64-mingw32; D=$P/dep/w64/lib
rm -rf "$K"; mkdir -p "$K"/{tools,include/{mingw,c++,ce,own},lib/sys,lib/own,clang/bin,licenses}
cp "$HERE"/{build_game.py,run_tool.py} "$K/"; cp "$HERE"/../port/pshome_setjmp.h "$K/include/own/"
# --- the lifter: only the scripts that are used, and our own changes
python3 -I - "$CE/tools" "$K/tools" <<'P'
import sys,os,shutil
from modulefinder import ModuleFinder
s,d=sys.argv[1:]; todo=['ppu_loader.py','ppu_lifter.py','spu_lifter.py','extract_spu_images.py','wrap_spu_elf.py','lift_jobmods.py','build_spu_workloads.py']; need=set(todo)
for t in todo:
    m=ModuleFinder(path=[s]+sys.path); m.run_script(os.path.join(s,t))
    need|={os.path.basename(x.__file__) for x in m.modules.values() if x.__file__ and os.path.dirname(x.__file__)==s}
for f in sorted(need): shutil.copy(os.path.join(s,f),d)
print('lifter:',' '.join(sorted(need)))
P
cp "$HERE"/{fix_game.py,patch_order.py,lift_home_jobs.py} "$K/tools/"
# --- headers: what the compiler really read for the game code
ninja -C "$B" -t deps | awk '/^[^ ]/{ok=($1 ~ /recompiled\/ppu_recomp|spu_recomp\.c\.obj|spu_workloads|jobmods_register/)} ok&&/^    /{print $1}' | sort -u > /tmp/deps.txt
while read -r f; do case $f in
  $CE/*) t=ce/${f#$CE/};; $G/13-win32/include/c++/*) t=c++/${f#$G/13-win32/include/c++/};; $M/include/*) t=mingw/${f#$M/include/};; *) continue;; esac
  mkdir -p "$K/include/$(dirname "$t")"; cp "$f" "$K/include/$t"; done < /tmp/deps.txt
# --- our own code and the libraries, and the order to link them in
{ echo '-m i386pep --subsystem console -Bstatic -s --major-image-version 0 --minor-image-version 0' | tr ' ' '\n'
for f in $M/lib/crt2.o $G/13-win32/crtbegin.o; do cp $f "$K/lib/sys/"; echo "@sys/$(basename $f)"; done
for f in $(ninja -C "$B" -t commands PSHomeRecomp.exe | tail -1 | tr ' ' '\n' | grep '\.obj$\|app\.rc\.res$' | grep -v 'ppu_recomp_[0-9]\|dir/spu/'); do t=$(basename "$f" .obj).o; [ -e "$K/lib/own/$t" ] && { echo "twice: $t" >&2; exit 1; }; cp "$B/$f" "$K/lib/own/$t"; echo "@own/$t"; done
echo @GAME
cp "$B/ps3recomp_sdk/libps3recomp_runtime.a" "$K/lib/own/"; x86_64-w64-mingw32-strip -g "$K/lib/own/"*.a "$K/lib/own/"*.o 2>/dev/null || true; echo @own/libps3recomp_runtime.a
syslib() { for l in "$@"; do echo "-l$l"; for d in $G/13-win32 $M/lib; do for e in .a .dll.a; do [ -f $d/lib$l$e ] && { cp --update=none $d/lib$l$e "$K/lib/sys/lib$l.a"; continue 3; }; done; done; echo "missing $l" >&2; exit 1; done; }
syslib dbghelp user32 gdi32 winmm d3d12 dxgi dxguid d3dcompiler_47 ole32 uuid winpthread ws2_32 bcrypt
for l in SPIRV glslang SPIRV-Tools-opt SPIRV-Tools glslang-default-resource-limits; do cp "$D/lib$l.a" "$K/lib/sys/"; echo "@sys/lib$l.a"; done
syslib ole32 kernel32 user32 gdi32 winspool shell32 oleaut32 uuid comdlg32 advapi32 stdc++
echo --start-group; syslib mingw32 gcc gcc_eh moldname mingwex msvcrt advapi32 shell32 user32 kernel32; echo --end-group
cp $G/13-win32/crtend.o "$K/lib/sys/"; echo @sys/crtend.o; } > "$K/lib/link.txt"
# --- the compiler
L=$(echo "$DL"/llvm-mingw-*); mkdir -p "$K/clang/lib/clang/18"
cp "$L"/bin/{ld.lld.exe,libLLVM-18.dll,libclang-cpp.dll,libc++.dll} "$K/clang/bin/"; for f in libunwind.dll libwinpthread-1.dll libffi-8.dll zlib1.dll libxml2-2.dll; do [ -f "$L/bin/$f" ] && cp "$L/bin/$f" "$K/clang/bin/"; done
cp "$L/bin/clang-18.exe" "$K/clang/bin/clang.exe"; cp -r "$L/lib/clang/18/include" "$K/clang/lib/clang/18/"
rm -rf "$K"/clang/lib/clang/18/include/{openmp_wrappers,cuda_wrappers,llvm_libc_wrappers,hlsl,sanitizer,fuzzer,orc,xray,profile}
# --- Python, without what is not used
cp -r "$DL/python" "$K/python"; cd "$K/python"; rm -rf tcl libs include Scripts pythonw.exe Lib/{test,idlelib,tkinter,lib2to3,ensurepip,site-packages,turtledemo,pydoc_data,unittest,sqlite3,dbm,curses,msilib,venv,distutils,wsgiref,xmlrpc,asyncio,email,http,xml,html,zoneinfo}
find . -name __pycache__ -prune -exec rm -rf {} +; find DLLs -type f ! -name '_ctypes.pyd' ! -name 'libffi*' ! -name '_multiprocessing.pyd' ! -name '_socket.pyd' ! -name 'select.pyd' ! -name '_queue.pyd' ! -name '_bz2.pyd' ! -name '_lzma.pyd' -delete
cp LICENSE.txt "$K/licenses/Python.txt"; cp "$L"/LICENSE* "$K/licenses/LLVM-mingw.txt"; cp "$CE/LICENSE" "$K/licenses/ps3recomp.txt"
cp /usr/share/doc/mingw-w64-common/copyright "$K/licenses/mingw-w64.txt"; cat /usr/share/doc/g*mingw-w64*/copyright | head -2000 > "$K/licenses/libstdc++ and libgcc.txt"
cp "$HERE"/licenses/*.txt "$K/licenses/"
# code.txt: what the compiled game depends on. The same code.txt in a newer kit: the player's PC only links again.
cd "$K"; { find tools include python clang -type f | sort | xargs -d '\n' sha256sum; sha256sum run_tool.py; } | sha256sum | cut -c1-16 > code.txt
find . -type f ! -name kit.txt ! -path './licenses/*' | sort | xargs -d '\n' sha256sum | sha256sum | cut -c1-16 > kit.txt
du -sh "$K" "$K"/*; cat kit.txt
