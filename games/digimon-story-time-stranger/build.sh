#!/bin/sh
# Builds dinput8.dll (x86-64 Windows) with MinGW-w64, e.g. apt install gcc-mingw-w64-x86-64.
set -e
cd "$(dirname "$0")"
x86_64-w64-mingw32-gcc -O2 -Wall -fno-tree-loop-distribute-patterns -fno-builtin -shared -s -o dinput8.dll memhack.c \
  -nostartfiles -nostdlib -Wl,--entry,DllMain -lkernel32 -luser32 -lgcc
echo "-> dinput8.dll"
