#!/bin/sh
# Prepare a build tree from the Wine checkout: copy programs/cmd and the applet programs, apply patches/, generate the
# IDL headers the sources include (widl) and the string table (Python). The result does not
# depend on the target, so one prepared tree feeds every platform's compiler.
#
# Usage: scripts/prepare.sh [PREPARED_DIR]
# Environment: UPSTREAM (Wine checkout, default ./upstream), WIDL (widl binary), PYTHON
set -eu

root=$(cd "$(dirname "$0")/.." && pwd)
up=${UPSTREAM:-$root/upstream}
out=${1:-$root/build/prepared}
python=${PYTHON:-python3}

if [ -z "${WIDL:-}" ]; then
  for w in widl x86_64-w64-mingw32-widl i686-w64-mingw32-widl; do
    if command -v "$w" >/dev/null 2>&1; then WIDL=$w; break; fi
  done
fi
[ -n "${WIDL:-}" ] || { echo "prepare: widl not found (Debian/Ubuntu: apt install mingw-w64-tools; MSYS2: pacman -S mingw-w64-ucrt-x86_64-tools)" >&2; exit 1; }
[ -f "$up/programs/cmd/wcmdmain.c" ] || { echo "prepare: no Wine checkout at $up (run scripts/fetch-upstream.sh)" >&2; exit 1; }

rm -rf "$out"
mkdir -p "$out/src/programs/cmd" "$out/gen"
cp "$up"/programs/cmd/*.c "$up"/programs/cmd/*.h "$up"/programs/cmd/cmd.rc "$out/src/programs/cmd/"
# Wine programs built into the same binary (port/src/applets.c): name, and the header with the
# ids of its .rc string table (empty: the program has no .rc).
applets="start:resources.h attrib:attrib.h find:resources.h findstr:findstr.h xcopy:xcopy.h where: \
  timeout:timeout.h fc: reg:resource.h"
for a in $applets; do
  name=${a%%:*}
  [ -f "$up/programs/$name/Makefile.in" ] || { echo "prepare: $up lacks programs/$name (rerun scripts/fetch-upstream.sh)" >&2; exit 1; }
  mkdir -p "$out/src/programs/$name"
  cp "$up/programs/$name"/*.c "$out/src/programs/$name/"
  for f in "$up/programs/$name"/*.h "$up/programs/$name"/*.rc; do [ -e "$f" ] && cp "$f" "$out/src/programs/$name/"; done
done

for p in "$root"/patches/*.patch; do
  [ -e "$p" ] || continue
  echo "prepare: applying $(basename "$p")"
  patch -s -p1 -N -d "$out/src" < "$p"
done

# Headers generated from IDL in a Wine build; cmd reaches them through shlwapi.h, start through shlobj.h.
for h in objidlbase oaidl objidl unknwn wtypes wtypesbase oleidl propidl shtypes servprov urlmon msxml ocidl \
         exdisp docobj shldisp shobjidl comcat propsys structuredquerycondition objectarray shobjidl_core; do
  if [ -f "$up/include/$h.idl" ]; then
    "$WIDL" -h -o "$out/gen/$h.h" -I "$up/include" "$up/include/$h.idl"
  fi
done

"$python" "$root/scripts/rc2c.py" "$out/src/programs/cmd/cmd.rc" "$out/gen/cmd_strings.c"
for a in $applets; do
  name=${a%%:*}
  [ -n "${a#*:}" ] || continue
  "$python" "$root/scripts/rc2c.py" --prefix "$name" --include "${a#*:}" \
    "$out/src/programs/$name/$name.rc" "$out/gen/${name}_strings.c"
done
git -C "$up" rev-parse HEAD > "$out/UPSTREAM_COMMIT" 2>/dev/null || cp "$root/WINE_COMMIT" "$out/UPSTREAM_COMMIT"
cp -R "$up/include" "$out/include"
# winnt.h stops on CPUs Windows does not run on (riscv64, s390x...). cmd never calls
# NtCurrentTeb (only __WINESRC__ inlines do): a declaration is enough there.
sed 's|^# error You must define NtCurrentTeb() for your architecture|NTSYSAPI struct _TEB * WINAPI NtCurrentTeb(void); /* wine-cmd: any other CPU */|' \
  "$out/include/winnt.h" > "$out/include/winnt.h.tmp" && mv "$out/include/winnt.h.tmp" "$out/include/winnt.h"
grep -q 'wine-cmd: any other CPU' "$out/include/winnt.h" || { echo "prepare: winnt.h NtCurrentTeb fallback not applied" >&2; exit 1; }
echo "prepare: ready in $out"
