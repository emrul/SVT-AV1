#!/usr/bin/env python3
"""Byte-identical gates for the unchanged-blocks hint.

usage: run_gates.py <harness-stock> <harness-new> <workdir> [--skip-gates]

  a) no hint                         == stock          (bit for bit)
  b) hint marking every block changed == stock
  c) truthful hint, repeat coding not allowed == stock (copy-only change)
  d) false hint: runs to completion, decodes   (output may differ)
With --skip-gates the truthful hint that allows repeat coding is also encoded and reported (not compared).
"""
import filecmp, os, subprocess, sys

stock, new, work = sys.argv[1:4]
os.makedirs(work, exist_ok=True)
sizes = [(1920, 1080), (1366, 768), (1282, 722)]
scenes = ["still", "caret", "box", "scroll", "full", "mixed"]
frames = 48
fail = 0


def enc(exe, w, h, scene, mode, tag):
    obu = f"{work}/{tag}.obu"
    r = subprocess.run([exe, "-w", str(w), "-h", str(h), "-n", str(frames), "-scene", scene, "-mode", mode,
                        "-o", obu, "-sizes", f"{work}/{tag}.txt"], capture_output=True, text=True)
    return obu, r.returncode, r.stdout.strip()


def check(label, ok):
    global fail
    print(("PASS " if ok else "FAIL ") + label, flush=True)
    fail += 0 if ok else 1


for (w, h) in sizes:
    for scene in scenes:
        key = f"{w}x{h}_{scene}"
        ref, rc, _ = enc(stock, w, h, scene, "nomap", f"{key}_stock")
        assert rc == 0, f"stock encode failed {key}"
        for gate, mode in (("a nomap", "nomap"), ("b allchanged", "allchanged"), ("c truthful", "truthful")):
            obu, rc, _ = enc(new, w, h, scene, mode, f"{key}_{mode}")
            check(f"{key} gate {gate}: encode rc={rc} identical", rc == 0 and filecmp.cmp(ref, obu, shallow=False))
        for mode in ("false", "false_skip"):
            obu, rc, _ = enc(new, w, h, scene, mode, f"{key}_{mode}")
            d = subprocess.run(["dav1d", "-q", "--demuxer", "section5", "-i", obu, "-o", f"{work}/{key}_{mode}.yuv"],
                               capture_output=True, text=True)
            check(f"{key} gate d {mode}: encode rc={rc}, decoder rc={d.returncode}", rc == 0 and d.returncode == 0)
            try:
                os.remove(f"{work}/{key}_{mode}.yuv")
            except OSError:
                pass
        if "--skip-gates" in sys.argv:
            obu, rc, _ = enc(new, w, h, scene, "truthful_skip", f"{key}_truthful_skip")
            print(f"INFO {key} truthful_skip bytes={os.path.getsize(obu)} stock={os.path.getsize(ref)}", flush=True)
print("FAILURES:", fail)
sys.exit(1 if fail else 0)
