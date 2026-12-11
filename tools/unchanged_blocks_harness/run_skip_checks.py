#!/usr/bin/env python3
"""Repeat-coding checks: encode with a truthful hint that allows repeat coding, decode, verify; compare with stock.

usage: run_skip_checks.py <harness-stock> <harness-new> <workdir> [debug]
With `debug` the library is run with UBDBG=1 (a local debug build that logs repeated superblocks).
"""
import os, subprocess, sys

stock, new, work = sys.argv[1:4]
debug = len(sys.argv) > 4
here = os.path.dirname(os.path.abspath(__file__))
os.makedirs(work, exist_ok=True)
frames = 40
fail = 0
for (w, h) in [(1920, 1080), (1366, 768), (1282, 722)]:
    for scene in ["still", "caret", "box", "scroll", "full", "mixed"]:
        key = f"{w}x{h}_{scene}"
        res = {}
        for tag, exe, mode in (("stock", stock, "nomap"), ("skip", new, "truthful_skip")):
            obu, yuv, src, log = (f"{work}/{key}_{tag}.{x}" for x in ("obu", "yuv", "src", "log"))
            env = dict(os.environ, **({"UBDBG": "1"} if debug and tag == "skip" else {}))
            r = subprocess.run([exe, "-w", str(w), "-h", str(h), "-n", str(frames), "-scene", scene, "-mode", mode,
                                "-o", obu, "-sizes", f"{work}/{key}_{tag}.txt", "-src", src],
                               capture_output=True, text=True, env=env)
            open(log, "w").write(r.stderr)
            d = subprocess.run(["dav1d", "-q", "--demuxer", "section5", "-i", obu, "-o", yuv], capture_output=True)
            args = [sys.executable, f"{here}/verify_decode.py", str(w), str(h), str(frames), src, yuv]
            if debug and tag == "skip":
                args.append(log)
            v = subprocess.run(args, capture_output=True, text=True)
            res[tag] = (r.returncode, d.returncode, v.returncode, os.path.getsize(obu), v.stdout)
            for f in (yuv, src):
                os.remove(f)
        ok = all(x == 0 for x in res["skip"][:3]) and res["stock"][0] == 0
        fail += 0 if ok else 1
        def kv(tag, k):
            for line in res[tag][4].splitlines():
                if line.startswith(k):
                    return line
        print(("PASS " if ok else "FAIL ") + key, f"bytes skip={res['skip'][3]} stock={res['stock'][3]}")
        print("   skip :", kv("skip", "luma PSNR"), "|", kv("skip", "superblocks"))
        print("   stock:", kv("stock", "luma PSNR"), "|", kv("stock", "superblocks"))
        if debug:
            print("   ", kv("skip", "encoder-reported"))
print("FAILURES:", fail)
sys.exit(1 if fail else 0)
