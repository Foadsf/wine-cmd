#!/bin/sh
# Developer probe: compile the upstream sources for the host and list unresolved symbols.
set -e
cd "$(dirname "$0")/.."
mkdir -p build/probe
CC=${CC:-cc}
BUILTIN=$($CC -print-file-name=include)
for f in batch builtins directory wcmdmain; do
  $CC -c -O1 -fshort-wchar -fno-builtin -nostdinc -D__WINESRC__ -D_WIN32_WINNT=0x0a00 \
    -include port/include/cmdport.h -Iport/include -Ibuild/gen \
    -Iupstream/include/msvcrt -Iupstream/include -Iupstream/programs/cmd -isystem "$BUILTIN" \
    -Wno-attributes -o build/probe/$f.o upstream/programs/cmd/$f.c
done
nm -u build/probe/*.o | awk '{print $2}' | sort -u
