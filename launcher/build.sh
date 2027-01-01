#!/bin/bash
# build.sh <out.exe> [extra flags]: builds the launcher with mingw-w64 (on Linux)
U=$(realpath -m "$1"); shift; cd "$(dirname "$0")"; O=$(mktemp -d); trap 'rm -r "$O"' EXIT
x86_64-w64-mingw32-windres launcher.rc -O coff -o $O/launcher.res && (cd 7z; for f in *.c; do x86_64-w64-mingw32-gcc -O2 -w -DZ7_ST -c $f -o $O/$f.o || exit 1; done) &&
x86_64-w64-mingw32-g++-posix -std=c++17 -O2 -D_WIN32_WINNT=0x0A00 -DZ7_ST -Wall -Wno-misleading-indentation -Wno-unknown-pragmas "$@" launcher.cpp $O/*.c.o $O/launcher.res -o "$U" -mwindows -static -s -lgdiplus -lole32 -luuid -lshell32 -lgdi32 -luser32 -lbcrypt -lwinhttp
