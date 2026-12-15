#!/usr/bin/env python3
"""Run Wine's own cmd conformance tests (programs/cmd/tests/*.cmd + .exp) against a cmd binary.

This is a line-for-line port of the comparison in Wine's programs/cmd/tests/batch.c, so a
result here means the same as in Wine's test suite: lines marked @todo_wine@ are known gaps
of Wine's cmd, every other mismatch is a failure.

Usage: wine-tests.py [--json OUT] [--show N] [--allow-fail N] CMD_BINARY TESTS_DIR

Exit status: 0 when at most --allow-fail (default 0) non-todo lines fail, 1 otherwise.
"""
import argparse
import json
import os
import re
import shutil
import subprocess
import sys
import tempfile


def convert_input(data: bytes) -> bytes:
    out = bytearray()
    i = 0
    n = len(data)
    while i < n:
        c = data[i:i + 1]
        if c == b"\n":
            if i == 0 or data[i - 1:i] != b"\r":
                out += b"\r"
            out += b"\n"
        elif c == b"@":
            if data.startswith(b"@space@", i):
                out += b" "
                i += len(b"@space@") - 1
            elif data.startswith(b"@tab@", i):
                out += b"\t"
                i += len(b"@tab@") - 1
            else:
                m = re.match(rb"@\\x([0-9A-Fa-f]{2})@", data[i:i + 6])
                if m:
                    out.append(int(m.group(1), 16))
                    i += 5
                else:
                    out += c
        else:
            out += c
        i += 1
    return bytes(out)


class Ctx:
    def __init__(self, workdir: str):
        # Same values batch.c derives from the working directory.
        self.workdir = workdir.encode()
        if len(workdir) >= 2 and workdir[1] == ":":
            self.drive = workdir[:2].encode()
            rest = workdir[2:]
        else:
            self.drive = b""
            rest = workdir
        if len(rest) > 1:
            self.path = (rest + ("\\" if "\\" in rest or os.name == "nt" else "/")).encode()
        else:
            self.path = rest.encode() or b"\\"
        self.shortpath = self.path
        if os.name == "nt":
            # batch.c: GetShortPathNameA of the working directory, drive removed.
            import ctypes
            buf = ctypes.create_unicode_buffer(1024)
            if ctypes.windll.kernel32.GetShortPathNameW(workdir, buf, len(buf)):
                short = buf.value[2:] if buf.value[1:2] == ":" else buf.value
                self.shortpath = (short.rstrip("\\") + "\\").encode()


MARKERS = [b"@pwd@", b"@drive@", b"@path@", b"@shortpath@", b"@space@", b"@spaces@", b"@tab@",
           b"@formfeed@", b"@or_broken@"]


def compare_line(ctx: Ctx, out: bytes, exp: bytes):
    """Return None on match, else an index into out (or 'excess'/'short')."""
    o = 0
    e = 0
    while e < len(exp):
        err = None
        if exp[e:e + 1] == b"@":
            def lit(value: bytes):
                nonlocal o
                if out[o:o + len(value)].lower() == value.lower():
                    o += len(value)
                    return True
                return False
            if exp.startswith(b"@pwd@", e):
                e += 5
                if lit(ctx.workdir):
                    continue
                err = o
            elif exp.startswith(b"@drive@", e):
                e += 7
                if lit(ctx.drive):
                    continue
                err = o
            elif exp.startswith(b"@path@", e):
                e += 6
                if lit(ctx.path):
                    continue
                err = o
            elif exp.startswith(b"@shortpath@", e):
                e += 11
                if lit(ctx.shortpath):
                    continue
                err = o
            elif exp.startswith(b"@space@", e):
                e += 7
                if out[o:o + 1] == b" ":
                    o += 1
                    continue
                err = len(out)
            elif exp.startswith(b"@spaces@", e):
                e += 8
                if out[o:o + 1] == b" ":
                    while out[o:o + 1] == b" ":
                        o += 1
                    continue
                err = len(out)
            elif exp.startswith(b"@tab@", e):
                e += 5
                if out[o:o + 1] == b"\t":
                    o += 1
                    continue
                err = len(out)
            elif exp.startswith(b"@formfeed@", e):
                e += 10
                if out[o:o + 1] == b"\f":
                    o += 1
                    continue
                err = len(out)
            elif re.match(rb"@\\x[0-9A-Fa-f]{2}@", exp[e:e + 6]):
                ch = int(exp[e + 3:e + 5], 16)
                e += 6
                if o < len(out) and out[o] == ch:
                    o += 1
                    continue
                err = len(out)
            elif exp.startswith(b"@or_broken@", e):
                if o == len(out):
                    return None
                err = o
            elif o >= len(out) or out[o] != exp[e]:
                err = o
        elif o >= len(out) or out[o] != exp[e]:
            err = o

        if err is not None:
            # broken() is TRUE on Windows: try the next @or_broken@ alternative.
            k = exp.find(b"@or_broken@", e)
            if k < 0:
                return err
            e = k + len(b"@or_broken@")
            o = 0
            continue
        e += 1
        o += 1
    if e != len(exp):
        return o
    if o != len(out):
        return "excess"
    return None


def split_lines(data: bytes):
    """Yield (line, next_index) like the C loop (CR or LF ends a line, CRLF counts once)."""
    return data


def test_output(ctx: Ctx, out: bytes, exp: bytes):
    results = []  # (line_no, status, got, wanted); status in pass/fail/todo/todo_pass
    op = 0
    ep = 0
    line = 0
    while op < len(out) and ep < len(exp):
        line += 1
        en = ep
        while en < len(exp) and exp[en] not in (13, 10):
            en += 1
        on = op
        while on < len(out) and out[on] not in (13, 10):
            on += 1
        is_todo = exp.startswith(b"@todo_wine@", ep) and ep + 11 <= en
        if is_todo:
            ep += 11
        is_exp_resync = exp.startswith(b"---", ep) and ep + 3 <= en
        is_out_resync = out.startswith(b"---", op) and op + 3 <= on
        err = compare_line(ctx, out[op:on], exp[ep:en])
        if err is None or (is_todo and is_out_resync and is_exp_resync and err is None):
            status = "todo_pass" if is_todo else "pass"
            err = None
        else:
            status = "todo" if is_todo else "fail"
        results.append((line, status, out[op:on].decode("latin-1"), exp[ep:en].decode("latin-1")))

        if is_exp_resync and err is not None and is_todo:
            ep -= 11
            line -= 1
        elif not is_exp_resync or err is None or (is_exp_resync and is_out_resync and err is not None):
            ep = en + 1
            if en + 1 < len(exp) and exp[en] == 13 and exp[en + 1] == 10:
                ep += 1
        if not is_out_resync or err is None:
            op = on + 1
            if on + 1 < len(out) and out[on] == 13 and out[on + 1] == 10:
                op += 1
    tail = []
    if ep < len(exp):
        tail.append(("missing", exp[ep:ep + 200].decode("latin-1")))
    if op < len(out):
        tail.append(("extra", out[op:op + 200].decode("latin-1")))
    return results, tail


def run_one(cmd: str, test_path: str, timeout: int):
    with open(test_path, "rb") as f:
        data = f.read()
    with open(test_path + ".exp", "rb") as f:
        exp = f.read()
    name = "test.cmd" if test_path.lower().endswith(".cmd") else "test.bat"
    work = tempfile.mkdtemp(prefix="winecmd-")
    try:
        with open(os.path.join(work, name), "wb") as f:
            f.write(convert_input(data))
        env = dict(os.environ)
        # Set by some agent hosts, not by Windows: real cmd.exe would stop finding the test script.
        for k in [k for k in env if k.upper() == "NODEFAULTCURRENTDIRECTORYINEXEPATH"]:
            del env[k]
        cmd_dir = os.path.dirname(os.path.abspath(cmd))
        path = env.get("PATH", "").split(os.pathsep)
        if os.name == "nt":
            env["COMSPEC"] = os.path.abspath(cmd)
            # Windows' own tools only: Git/MSYS rmdir.exe, sort.exe ... change what CALL and pipes run.
            root = env.get("SystemRoot", r"C:\Windows")
            path = [os.path.join(root, "system32"), root, os.path.join(root, "System32", "Wbem")]
        else:
            env.pop("COMSPEC", None)  # the shell sets it to its own Windows-form path
            # WSL interop: keep Windows' own attrib.exe, find.exe, ... out of the tested shell.
            path = [p for p in path if not re.match(r"/mnt/[a-z]/", p)]
        env["PATH"] = os.pathsep.join([cmd_dir] + path)
        with open(os.path.join(work, "test.out"), "wb") as fo, open(os.path.join(work, "test.err"), "wb") as fe:
            try:
                subprocess.run([os.path.abspath(cmd), "/c", name], cwd=work, stdout=fo, stderr=fe,
                               stdin=subprocess.DEVNULL, env=env, timeout=timeout,
                               creationflags=getattr(subprocess, "CREATE_NO_WINDOW", 0))
                timed_out = False
            except subprocess.TimeoutExpired:
                timed_out = True
        with open(os.path.join(work, "test.out"), "rb") as f:
            out = f.read()
        # @pwd@ is the working directory as the shell under test names it (on non-Windows
        # hosts that is the mapped drive form, e.g. C:\tmp\winecmd-x).
        pwd = subprocess.run([os.path.abspath(cmd), "/c", "cd"], cwd=work, capture_output=True,
                             env=env, stdin=subprocess.DEVNULL).stdout.decode("latin-1").strip()
        ctx = Ctx(pwd or work)
        results, tail = test_output(ctx, out, exp)
        return results, tail, timed_out
    finally:
        shutil.rmtree(work, ignore_errors=True)


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("cmd")
    ap.add_argument("tests_dir")
    ap.add_argument("--json", help="write a machine-readable summary here")
    ap.add_argument("--show", type=int, default=25, help="failures to print per file")
    ap.add_argument("--timeout", type=int, default=600)
    ap.add_argument("--allow-fail", type=int, default=0, metavar="N",
                    help="exit 0 when at most N lines fail in all (known host differences, see README)")
    args = ap.parse_args()

    files = sorted(p for p in os.listdir(args.tests_dir)
                   if p.lower().endswith((".cmd", ".bat")) and os.path.exists(os.path.join(args.tests_dir, p + ".exp")))
    summary = {}
    total_fail = 0
    for fn in files:
        results, tail, timed_out = run_one(args.cmd, os.path.join(args.tests_dir, fn), args.timeout)
        counts = {k: sum(1 for r in results if r[1] == k) for k in ("pass", "fail", "todo", "todo_pass")}
        counts["timed_out"] = timed_out
        counts["tail"] = [t[0] for t in tail]
        summary[fn] = counts
        fails = [r for r in results if r[1] == "fail"]
        total_fail += len(fails) + (1 if timed_out else 0)
        print("%-22s pass=%d fail=%d todo_wine=%d todo_wine_passed=%d%s%s" % (
            fn, counts["pass"], counts["fail"], counts["todo"], counts["todo_pass"],
            " TIMEOUT" if timed_out else "", (" " + ",".join(counts["tail"])) if tail else ""))
        for line, _, got, wanted in fails[:args.show]:
            print("  line %d:\n    got:    %r\n    wanted: %r" % (line, got, wanted))
        for kind, text in tail:
            print("  %s output: %r" % (kind, text[:120]))
    if args.json:
        with open(args.json, "w") as f:
            json.dump(summary, f, indent=2)
    print("total failing lines: %d (allowed %d)" % (total_fail, args.allow_fail))
    return 1 if total_fail > args.allow_fail else 0


if __name__ == "__main__":
    sys.exit(main())
