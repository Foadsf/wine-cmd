# wine-cmd

The Windows command processor, `cmd.exe`, as a single executable for Linux, macOS, FreeBSD and Windows on x86, x86_64, ARM, RISC-V, POWER and IBM Z.

This is not a new implementation. It is [Wine](https://www.winehq.org/)'s `programs/cmd`, compiled from Wine's own sources, with a thin layer underneath that provides the ~150 Win32 and C runtime functions cmd calls. Batch files, `FOR /F`, delayed expansion, `SETLOCAL`, pipes, redirection and the rest behave the way Wine's cmd behaves, which Wine checks against real Windows with its test suite. That test suite runs on every build here too.

A scheduled workflow follows Wine: when `programs/cmd` changes upstream, it moves to the new commit, re-applies the patches, runs the tests and publishes a release. Nothing here duplicates cmd's code, so there is no fork to maintain.

## Install

Take the file for your platform from the [latest release](https://github.com/Foadsf/wine-cmd/releases/latest):

| Platform | File |
|---|---|
| Linux x86_64, x86, aarch64, armv7, riscv64, ppc64le, s390x | `wine-cmd-linux-<arch>` (static, any distribution) |
| macOS 11+ (Apple silicon and Intel) | `wine-cmd-macos-universal` |
| FreeBSD x86_64 | `wine-cmd-freebsd-x86_64` (static) |
| Windows x86_64, x86, aarch64 | `wine-cmd-windows-<arch>.exe` (static) |

```sh
base=https://github.com/Foadsf/wine-cmd/releases/latest/download
curl -LO $base/wine-cmd-linux-x86_64 -LO $base/wine-cmd-linux-x86_64.sha256
sha256sum -c wine-cmd-linux-x86_64.sha256
sudo install wine-cmd-linux-x86_64 /usr/local/bin/cmd
cmd
```

Every file has a `.sha256` beside it, and `SHA256SUMS` lists them all.

## Use

```text
$ cmd /c ver

Microsoft Windows 10.0.19045

$ cmd /c "for /l %i in (1,1,3) do @echo %i"
1
2
3
$ cmd build.cmd
```

`cmd` with no arguments is interactive: line editing, history (arrows, F3) and Ctrl-C work in a terminal. To embed it in a terminal app, spawn it under a PTY like any other shell.

### Drives and paths

cmd sees drive letters; the host sees directories. By default `C:` is `/`, so `/home/me/project` is `C:\home\me\project`. Map more with `WINECMD_DRIVES`:

```sh
WINECMD_DRIVES="D=/mnt/data;W=/home/me/work" cmd
```

Names are matched case-insensitively, as on Windows. Files whose names start with a dot are hidden. `PATH` is converted both ways: cmd sees a `;`-separated list of `C:\...` entries, and programs it starts get the host form back.

### Running host programs

Programs on `PATH` run without an extension: `ls`, `git`, `python3` work from a batch file. `PATHEXT` gets a `.` entry for that, so `.bat`/`.cmd` (and `.exe`, where one exists) still win. A builtin name is never taken over by a host program, so `echo` and `CALL rmdir` stay cmd's own.

### Environment

Variables keep their values from the host. cmd also finds the ones Windows always sets: `COMSPEC` (this binary), `SystemRoot` and `windir` (its directory), `PATHEXT`, `OS=Windows_NT`, `COMPUTERNAME`, `USERNAME`, `USERPROFILE`, `HOMEDRIVE`/`HOMEPATH`, `TEMP`/`TMP`. Any you set yourself are left alone.

### Line endings

Output uses CRLF, as on Windows, because scripts and their tests depend on it.

### START and ATTRIB

On Windows, cmd's `START` runs `start.exe` and `ATTRIB` is a separate program. Both are Wine programs too and are compiled into the same binary. Run under the name `start` or `attrib` (a link or a copy), the binary acts as that program. On non-Windows hosts the `R` attribute maps to the write permission of files. On directories it is the sticky bit, because Windows does not let a read-only directory stop anything.

## Status

Wine's tests (`programs/cmd/tests`, 2,695 checked lines) on this release's sources:

| Host | `test_builtins.bat` | `test_builtins.cmd` | `test_cmdline.cmd` |
|---|---|---|---|
| Linux x86_64 | 240/241 | 2296/2306 | 148/148 |
| Windows x86_64 | 240/241 | 2305/2306 | 148/148 |

Release notes give the numbers for each platform from the CI run that built it. Lines Wine marks `@todo_wine@` are known gaps in Wine's cmd itself and are not counted. The remaining failures are cases that only Windows can satisfy:

- `MKLINK /J` (NTFS junctions);
- `certutil` and a hard-coded `C:\Windows\System32\cmd.exe` used by the test;
- `ftype cmdfile`, which depends on the registry of the machine running the test;
- creating files in the root of `C:`, which is `/` here.

The registry is empty, so `ASSOC` and `FTYPE` list nothing. `COLOR`, `TITLE` and `CLS` use VT escape sequences.

## Build

You need a C compiler, Python 3 and Wine's `widl` (Debian/Ubuntu `mingw-w64-tools`, MSYS2 `mingw-w64-*-tools`):

```sh
sh scripts/fetch-upstream.sh        # sparse, blobless checkout of Wine at WINE_COMMIT
sh scripts/prepare.sh               # copy, patch, generate headers and string tables
sh scripts/build.sh build/cmd       # CC=clang, LDFLAGS=-static ... as needed
python3 scripts/wine-tests.py build/cmd upstream/programs/cmd/tests
```

On Windows, build in an MSYS2 shell (`UCRT64`, `CLANGARM64`, ...) with `scripts/build.sh build/cmd.exe`: Wine's cmd then compiles against the real Win32 API and the port layer is not used.

On Windows you can also check the binary against Windows' own cmd: `scripts/compare-cmd.py` runs the same scripts under both shells and diffs stdout, stderr and the exit code. Each script runs eight empty directories below a private root, so a test that climbs out of its folder cannot reach real files. Pass `--wine` for Wine's test files; it expands their `@space@` and `@tab@` placeholders.

```powershell
python scripts\compare-cmd.py C:\Windows\System32\cmd.exe build\cmd.exe tests\compare\*.cmd
```

Patches 0005 to 0007 make Wine's cmd behave like Windows' where Wine differs:

- `cmd /c` returns the last command's result, not ERRORLEVEL;
- `exit` and `exit /b` without a number keep ERRORLEVEL;
- a line such as `@a & b` echoes nothing;
- error messages use Windows' English wording;
- CD, REN, MOVE and DEL report the failures that Windows reports.

On Windows 11 (build 26300), with these patches:

- 11 of the 12 scripts in `tests/compare` give identical output, including the exit codes in `12-exit-codes.cmd`. The exception is one extra space when a bracketed block is piped.
- Wine's `test_cmdline.cmd` gives identical output.

What still differs in Wine's other test files are commands Wine implements differently, such as BREAK, MKLINK's help text, and the ASSOC and FTYPE messages. On Linux and macOS a process exit code keeps only its low 8 bits, so SET /A's error codes (0x400023CC and up) are correct in ERRORLEVEL but truncated as an exit status.

## How it works

| Directory | What |
|---|---|
| `WINE_COMMIT` | the Wine commit this release is built from |
| `patches/` | four small patches to Wine's sources, each with a description; the build stops if one no longer applies |
| `port/include/cmdport*.h` | forced include: renames the C runtime calls so cmd's 16-bit `wchar_t` never reaches the host libc |
| `port/src/crt.c` | the wide-string and `printf` functions cmd uses, with Windows semantics |
| `port/src/posix_*.c` | the Win32 API on POSIX: files and find, paths and drives, console (VT), processes, environment, time and locale |
| `port/src/applets.c` | which Wine program runs (cmd, start, attrib) |
| `scripts/rc2c.py` | turns the programs' `.rc` string tables into C, for `LoadStringW` |
| `scripts/wine-tests.py` | a line-for-line port of the comparison in Wine's `programs/cmd/tests/batch.c` |

Workflows: `ci.yml` builds and tests every push, `release.yml` publishes a tag, and `sync-upstream.yml` checks Wine daily.

## License

LGPL-2.1-or-later, the license of Wine, whose code this is. See [LICENSE](LICENSE). Not affiliated with WineHQ or Microsoft. "Windows" is a trademark of Microsoft.
