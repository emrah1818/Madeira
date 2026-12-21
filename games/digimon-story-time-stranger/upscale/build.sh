#!/bin/sh
# Builds DigimonUpscale.dll (x86-64 Windows) with MinGW-w64's POSIX-thread g++
# (apt install g++-mingw-w64-x86-64-posix). The compute shaders are precompiled in gen/;
# tools/hlslc.c rebuilds them from the .hlsl files with vkd3d-shader's HLSL compiler.
set -e
cd "$(dirname "$0")"
x86_64-w64-mingw32-g++-posix -std=c++17 -O2 -Wall -Igen -shared -static -static-libgcc -static-libstdc++ -s \
  -o DigimonUpscale.dll upscale.cpp -luuid
echo "-> DigimonUpscale.dll"
