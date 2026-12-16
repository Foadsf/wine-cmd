#!/usr/bin/env python3
"""Run the same batch scripts under two cmd binaries and diff what they print.

Usage: compare-cmd.py [--wine] [--show N] [--timeout S] [--save DIR] REFERENCE_CMD CANDIDATE_CMD SCRIPT...

Typically REFERENCE_CMD is Windows' own C:\\Windows\\System32\\cmd.exe and CANDIDATE_CMD
this project's build. Each script runs in a fresh empty directory under each shell, with
stdin from NUL. Before comparing, the directory and the shell's own path are replaced by
placeholders, and the version banner (VER) by <VER>; everything else must match byte for byte,
stdout and stderr separately, and so must the exit code.

Exit status: 0 when every script matches, 1 otherwise.
"""
import argparse
import difflib
import os
import re
import shutil
import subprocess
import sys
import tempfile


def short_path(p: str) -> str:
    if os.name != "nt":
        return p
    import ctypes
    buf = ctypes.create_unicode_buffer(1024)
    return buf.value if ctypes.windll.kernel32.GetShortPathNameW(p, buf, len(buf)) else p


def wine_convert():
    """convert_input() from wine-tests.py: expands @space@, @tab@ and @\\xHH@ as Wine's batch.c does."""
    import importlib.util
    spec = importlib.util.spec_from_file_location("wine_tests", os.path.join(os.path.dirname(__file__), "wine-tests.py"))
    mod = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(mod)
    return mod.convert_input


# The script runs JAIL_DEPTH empty directories below a private root, so a test that climbs
# out of its directory with "cd .." (as Wine's tests do when a placeholder is left unexpanded)
# lands in the jail, not in a real directory whose files it would then delete.
JAIL_DEPTH = 8


def escaped(base: str, work: str) -> list:
    """Paths the script created outside its own directory, inside the jail."""
    found = []
    for d, dirs, files in os.walk(base):
        if os.path.normcase(d) == os.path.normcase(work):
            dirs[:] = []
            continue
        rel = os.path.relpath(d, base)
        depth = 0 if rel == "." else rel.count(os.sep) + 1
        expected = "s" if depth < JAIL_DEPTH else "work"
        found += [os.path.join(d, n) for n in dirs if n != expected]
        found += [os.path.join(d, n) for n in files]
        dirs[:] = [n for n in dirs if n == expected]
    return found


def run(cmd: str, script: str, timeout: int, convert=None):
    base = tempfile.mkdtemp(prefix="cmpcmd-")
    work = os.path.join(base, *(["s"] * JAIL_DEPTH), "work")
    os.makedirs(work)
    try:
        name = os.path.basename(script)
        with open(script, "rb") as f:
            data = f.read()
        if convert:
            data = convert(data)
        data = data.replace(b"\r\n", b"\n").replace(b"\n", b"\r\n")
        with open(os.path.join(work, name), "wb") as f:
            f.write(data)
        env = {k: v for k, v in os.environ.items() if k.upper() != "NODEFAULTCURRENTDIRECTORYINEXEPATH"}
        cmd = os.path.abspath(cmd)
        env["COMSPEC"] = cmd
        if os.name == "nt":
            root = env.get("SystemRoot", r"C:\Windows")
            env["PATH"] = os.pathsep.join([os.path.dirname(cmd), os.path.join(root, "system32"), root,
                                           os.path.join(root, "System32", "Wbem")])
        try:
            r = subprocess.run([cmd, "/c", name], cwd=work, capture_output=True,
                               stdin=subprocess.DEVNULL, env=env, timeout=timeout,
                               creationflags=getattr(subprocess, "CREATE_NO_WINDOW", 0))
            out, err, rc = r.stdout, r.stderr, r.returncode
        except subprocess.TimeoutExpired as e:
            out, err, rc = e.stdout or b"", (e.stderr or b"") + b"<TIMEOUT>", None
        outside = [os.path.relpath(p, base) for p in escaped(base, work)]
        if outside:
            err += b"\r\n<ESCAPED: created outside its directory: " + "; ".join(outside[:5]).encode("utf-8", "replace") + b">"
            print("WARNING  %s under %s left its directory: %s" % (name, cmd, "; ".join(outside[:5])), file=sys.stderr)
        return normalise(out, work, cmd), normalise(err, work, cmd), rc
    finally:
        shutil.rmtree(base, ignore_errors=True)


VER = re.compile(rb"Microsoft Windows (\[Version [0-9.]+\]|[0-9]+\.[0-9]+\.[0-9]+)")


def normalise(data: bytes, work: str, cmd: str) -> list:
    text = VER.sub(b"<VER>", data)
    short = short_path(work)
    pairs = [(work, b"<DIR>"), (short, b"<DIR>"), (cmd, b"<CMD>"),
             # the same paths without their drive, as %~p0 prints them
             (os.path.splitdrive(work)[1], b"<DIR>"), (os.path.splitdrive(short)[1], b"<DIR>")]
    if os.name != "nt":  # the port shows /tmp/x as C:\tmp\x
        dos = work.replace("/", "\\")
        pairs[:0] = [("C:" + dos, b"<DIR>"), (dos, b"<DIR>")]
    for path, tag in pairs:
        if not path:
            continue
        text = re.sub(re.escape(path.encode("mbcs" if os.name == "nt" else "utf-8")), tag, text,
                      flags=re.IGNORECASE)
    return text.decode("latin-1").split("\r\n")


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("reference")
    ap.add_argument("candidate")
    ap.add_argument("scripts", nargs="+")
    ap.add_argument("--show", type=int, default=40, help="diff lines to print per script")
    ap.add_argument("--timeout", type=int, default=120)
    ap.add_argument("--save", metavar="DIR", help="write each normalised stream to DIR/<script>.<ref|cand>.<stream>")
    ap.add_argument("--wine", action="store_true",
                    help="scripts are Wine test files: expand @space@, @tab@ and @\\xHH@ first")
    a = ap.parse_args()
    convert = wine_convert() if a.wine else None

    bad = 0
    for script in a.scripts:
        ref = run(a.reference, script, a.timeout, convert)
        cand = run(a.candidate, script, a.timeout, convert)
        if a.save:
            os.makedirs(a.save, exist_ok=True)
            for who, res in (("ref", ref), ("cand", cand)):
                for stream, lines in (("stdout", res[0]), ("stderr", res[1])):
                    name = "%s.%s.%s" % (os.path.basename(script), who, stream)
                    with open(os.path.join(a.save, name), "w", encoding="utf-8", newline="\n") as f:
                        f.write("\n".join(lines) + "\n")
        problems = []
        for label, r, c in (("stdout", ref[0], cand[0]), ("stderr", ref[1], cand[1])):
            if r != c:
                diff = list(difflib.unified_diff(r, c, "reference " + label, "candidate " + label, lineterm="", n=1))
                problems.append((label, diff))
        same_rc = ref[2] == cand[2]
        total = len(ref[0])
        if not problems and same_rc:
            print("SAME  %-28s %d lines, exit %s" % (os.path.basename(script), total, ref[2]))
            continue
        bad += 1
        changed = sum(1 for _, d in problems for l in d if l[:1] in "+-" and l[:3] not in ("+++", "---"))
        print("DIFF  %-28s %d lines, %d differing; exit %s vs %s" % (
            os.path.basename(script), total, changed, ref[2], cand[2]))
        for label, diff in problems:
            for line in diff[:a.show]:
                print("      " + line)
            if len(diff) > a.show:
                print("      ... %d more" % (len(diff) - a.show))
    print("%d of %d scripts differ" % (bad, len(a.scripts)))
    return 1 if bad else 0


if __name__ == "__main__":
    sys.exit(main())
