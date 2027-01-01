#!/bin/bash
# FFmpeg n7.1.1 from https://github.com/FFmpeg/FFmpeg, only decoders; in libavcodec/Makefile aom_film_grain.o is added to OBJS-yes (h2645_sei.o needs it)
set -e
cd "${1:?folder with the FFmpeg source in src}"; R=$PWD
C="--disable-everything --disable-programs --disable-doc --disable-avdevice --disable-avformat --disable-avfilter --disable-swscale --disable-swresample --disable-postproc --disable-network --enable-shared --disable-static --disable-debug --disable-autodetect --enable-decoder=h264,mpeg2video,mpeg4,vc1,aac,ac3,mp3float,mp2float,atrac3,atrac3p --enable-parser=h264,aac --disable-hwaccels"
mkdir -p lin win; 
(cd lin && ../src/configure --prefix=$R/outlin $C >/dev/null && make -j2 >/dev/null 2>&1 && make install >/dev/null 2>&1)
(cd win && ../src/configure --prefix=$R/outwin $C --arch=x86_64 --target-os=mingw32 --cross-prefix=x86_64-w64-mingw32- --enable-cross-compile --enable-w32threads --extra-ldflags="-static-libgcc" >/dev/null && make -j2 >/dev/null 2>&1 && make install >/dev/null 2>&1)
echo done
