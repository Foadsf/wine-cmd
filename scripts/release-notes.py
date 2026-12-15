#!/usr/bin/env python3
"""Write the Markdown notes of a release from the CI test results and checksums.

Usage: release-notes.py --tag TAG --wine COMMIT --results DIR --sums SHA256SUMS
"""
import argparse
import json
import os

EMULATED = {"linux-armv7", "linux-riscv64", "linux-ppc64le", "linux-s390x"}


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--tag", required=True)
    ap.add_argument("--wine", required=True)
    ap.add_argument("--results", required=True)
    ap.add_argument("--sums", required=True)
    a = ap.parse_args()

    rows = []
    for fn in sorted(os.listdir(a.results)):
        if not (fn.startswith("results-") and fn.endswith(".json")):
            continue
        plat = fn[len("results-"):-len(".json")]
        with open(os.path.join(a.results, fn)) as f:
            res = json.load(f)
        passed = sum(v["pass"] + v["todo_pass"] for v in res.values())
        failed = sum(v["fail"] for v in res.values())
        how = "QEMU" if plat in EMULATED else "native"
        rows.append("| %s | %d | %d | %s |" % (plat, passed, failed, how))

    sums = open(a.sums).read().strip()
    wine = a.wine.strip()
    print(f"""Windows `cmd.exe` built from Wine's `programs/cmd` at [`{wine[:12]}`](https://gitlab.winehq.org/wine/wine/-/tree/{wine}/programs/cmd), as one self-contained executable per platform. `start` and `attrib` (also Wine's) are built in.

## Install

Download the file for your platform, check it, make it executable and put it on your `PATH`:

```sh
base=https://github.com/Foadsf/wine-cmd/releases/download/{a.tag}
curl -LO $base/wine-cmd-linux-x86_64 -LO $base/wine-cmd-linux-x86_64.sha256
sha256sum -c wine-cmd-linux-x86_64.sha256
chmod +x wine-cmd-linux-x86_64
sudo install wine-cmd-linux-x86_64 /usr/local/bin/cmd
cmd /c ver
```

On Windows the `.exe` runs as is. Linux binaries are static (musl), so any distribution works; the macOS binary is universal (Apple silicon and Intel).

## Verified

Each binary ran Wine's own cmd conformance tests (`programs/cmd/tests`: `test_builtins.bat`, `test_builtins.cmd`, `test_cmdline.cmd`) in CI before this release. Lines Wine marks as known gaps are not counted; the remaining failures are cases that need Windows itself (registry associations, NTFS junctions, `certutil`, a hard-coded `C:\\Windows`), listed in the README.

| Platform | Lines passed | Lines failed | Run |
|---|---|---|---|
""" + "\n".join(rows) + f"""

## Testers wanted

- Real hardware for the architectures tested only under QEMU (armv7, riscv64, ppc64le, s390x).
- Interactive use (line editing, Ctrl-C, colours) in your terminal emulator: CI only runs scripts.
- macOS on Intel: the universal binary's x86_64 half is only smoke-tested (under Rosetta).

Report what you find in the issues, with the output of `cmd /c ver` and your OS.

## SHA-256

```
{sums}
```
""")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
