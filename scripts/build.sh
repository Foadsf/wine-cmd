#!/bin/sh
# Compile a prepared tree (scripts/prepare.sh) into one cmd binary.
#
# Usage: scripts/build.sh [OUTPUT]          default: build/cmd (build/cmd.exe for Windows)
# Environment:
#   PREPARED  prepared tree (default build/prepared)
#   CC        C compiler: gcc, clang, "zig cc -target aarch64-linux-musl", x86_64-w64-mingw32-gcc, ...
#   TARGET    posix (default) or windows
#   CFLAGS / LDFLAGS  extra flags (e.g. LDFLAGS=-static)
set -eu

root=$(cd "$(dirname "$0")/.." && pwd)
prep=${PREPARED:-$root/build/prepared}
CC=${CC:-cc}
target=${TARGET:-}
if [ -z "$target" ]; then
  case "$($CC -dumpmachine 2>/dev/null || echo unknown)" in
    *mingw*|*windows*|*cygwin*) target=windows ;;
    *) target=posix ;;
  esac
fi
if [ "$target" = windows ]; then default_out=$root/build/cmd.exe; else default_out=$root/build/cmd; fi
out=${1:-$default_out}
obj=$(dirname "$out")/obj-$(basename "$out")
rm -rf "$obj"
mkdir -p "$obj"

src=$prep/src/programs/cmd
inc=$prep/include
gen=$prep/gen
port=$root/port

# Compiler's own headers (stdarg.h & co.) after Wine's msvcrt ones.
builtin=$($CC -print-file-name=include 2>/dev/null || true)
case "$builtin" in
  /*|[A-Za-z]:*) ;;
  *) builtin="$($CC -print-resource-dir 2>/dev/null)/include" ;;
esac

common_win="-O2 -nostdinc -D_WIN32_WINNT=0x0a00 -DWINE_CMDPORT \
  -include $port/include/cmdport.h -I$port/include -I$gen -I$src -I$inc/msvcrt -I$inc \
  -isystem $builtin -Wno-attributes -Wno-unknown-pragmas -fno-strict-aliasing"

if [ "$target" = windows ]; then
  # The toolchain's C runtime: UCRT (MSYS2 UCRT64, CLANG*) or the older msvcrt.dll (MINGW32).
  crt=$(printf '#include <_mingw.h>\n__MSVCRT_VERSION__\n' | $CC -E -P - 2>/dev/null | tail -n 1)
  case "$crt" in *[eE]00*) ucrt=-D_UCRT ;; *) ucrt=-D_MSVCR_VER=0 ;; esac  # Wine's headers default to UCRT
  wflags="$common_win -D__WINESRC__ -municode $ucrt -D_USER32_ -D_KERNEL32_"
  libs="-municode -static -lshell32 -lshlwapi -luser32 -ladvapi32 -lntdll -lpathcch"
  port_win="$port/src/strings.c $port/src/applets.c $port/src/win_applet.c"
  port_posix=""
else
  # WINE_NO_LONG_TYPES: DWORD/ULONG/LONG are int-sized on every host, as Wine has them on LP64;
  # on 32-bit hosts that is the same ABI and keeps the port's definitions one type.
  wflags="$common_win -DWINE_NO_LONG_TYPES -fshort-wchar -fno-builtin -DCMDPORT_EXTENSIONLESS_EXECUTABLES"
  libs="-pthread"
  port_win="$port/src/strings.c $port/src/applets.c $port/src/crt.c"
  port_posix="$port/src/posix_base.c $port/src/posix_path.c $port/src/posix_file.c \
    $port/src/posix_console.c $port/src/posix_process.c $port/src/posix_misc.c"
fi

# Wine programs built into the same binary as applets (see port/src/applets.c).
applets="start attrib find findstr xcopy where timeout fc reg"

objs=""
for f in "$src"/batch.c "$src"/builtins.c "$src"/directory.c "$src"/wcmdmain.c "$gen"/cmd_strings.c $port_win; do
  o=$obj/$(basename "$f" .c).o
  extra=""
  [ "$f" = "$src/wcmdmain.c" ] && extra="-Dwmain=cmd_wmain"
  # shellcheck disable=SC2086
  $CC $wflags $extra ${CFLAGS:-} -c "$f" -o "$o"
  objs="$objs $o"
done
for a in $applets; do
  adir=$prep/src/programs/$a
  for f in "$adir"/*.c; do
    o=$obj/app_${a}_$(basename "$f" .c).o
    # shellcheck disable=SC2086
    # stdio.h: Wine's build reaches it through its own headers; FILE and stderr are used unqualified.
    $CC $wflags -include stdio.h -Dwmain=${a}_wmain -I"$adir" ${CFLAGS:-} -c "$f" -o "$o"
    objs="$objs $o"
  done
  if [ -f "$gen/${a}_strings.c" ]; then
    # shellcheck disable=SC2086
    $CC $wflags -include stdio.h -I"$adir" ${CFLAGS:-} -c "$gen/${a}_strings.c" -o "$obj/app_${a}_strings.o"
    objs="$objs $obj/app_${a}_strings.o"
  fi
done
wine_objs=$objs
for f in $port_posix "$port/src/debug.c"; do
  o=$obj/$(basename "$f" .c).o
  # shellcheck disable=SC2086
  $CC -O2 -D_GNU_SOURCE -DWINE_NO_LONG_TYPES -I$port/include -I$gen -I$inc -Wno-attributes -Wno-unknown-pragmas -fno-strict-aliasing ${CFLAGS:-} -c "$f" -o "$o"
  objs="$objs $o"
done

# On x86_64 Wine's headers make every C runtime function ms_abi (__cdecl): one that code
# compiled against them takes from the host libc gets its arguments in the wrong registers
# (toupper('E') saw garbage). cmdport_posix.h routes them all through the port; fail the build
# if one slips past. Compiler-generated calls (memset for struct copies...) use the host ABI.
NM=${NM:-nm}
case "$target:$($CC -dumpmachine 2>/dev/null)" in
  posix:x86_64*|posix:amd64*)
    if command -v "$NM" >/dev/null 2>&1; then
      # shellcheck disable=SC2086
      defined=$($NM -g --defined-only $objs 2>/dev/null | awk 'NF == 3 { print $3 }' | sed 's/^_//' | sort -u)
      # shellcheck disable=SC2086
      host=$($NM -u $wine_objs 2>/dev/null | awk 'NF && $NF !~ /:$/ { print $NF }' | sed 's/^_//' | sort -u |
        grep -vxE '_*stack_chk_(fail|guard)|_*(memset|memcpy|memmove|bzero)|_*chkstk(_darwin)?|_*u?(div|mod)[dt]i3|GLOBAL_OFFSET_TABLE_|_*tls_get_addr|dyld_stub_binder' |
        while read -r s; do echo "$defined" | grep -qx "$s" || echo "$s"; done)
      if [ -n "$host" ]; then
        echo "build: Wine code calls the host C library (ms_abi mismatch); map these in port/include/cmdport_posix.h:" $host >&2
        exit 1
      fi
    else
      echo "build: $NM not found, skipping the C runtime ABI check" >&2
    fi ;;
esac

# shellcheck disable=SC2086
$CC -o "$out" $objs $libs ${LDFLAGS:-}
if [ "$target" != windows ]; then
  # Scripts call "cmd.exe" by name: make that name reach this binary too.
  ln -sf "$(basename "$out")" "$(dirname "$out")/cmd.exe"
fi
echo "build: $out"
