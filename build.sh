#!/bin/sh
# Builds dist/swiftsnip.exe with mingw-w64.
set -e
mkdir -p dist
x86_64-w64-mingw32-windres src/app.rc -O coff -o dist/app.res
x86_64-w64-mingw32-g++ -std=c++17 -O2 -Wall -municode -DUNICODE -D_UNICODE -mwindows -static -s src/main.cpp dist/app.res \
  -o dist/swiftsnip.exe -lgdiplus -lgdi32 -luser32 -lshell32 -lole32 -ladvapi32 -lmsimg32 -luuid
rm dist/app.res
