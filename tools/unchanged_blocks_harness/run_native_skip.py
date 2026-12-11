"""Native rate-control frame-skip gates.

run_native_skip.py <stock harness> <new harness> [<new harness built with the repeat-report debug patch>]

Harnesses are native_skip_harness.c built against the stock library (no -DUB_HAVE_FIELD) and the fork (-DUB_HAVE_FIELD).
For scenes alt and light, skip limits 0, 1, 2 and two bitrates:
  a) no hint, all-changed hint and truthful hint without the repeat flag: output (queued pictures, packets, key flags,
     bitstream hash) identical to stock, with native skips happening;
  b) truthful hint with repeat coding, whose bitstream differs by design: every accepted picture yields exactly one packet,
     in order, with pts and key flags as the host asserts, and no more consecutive skips than the limit;
  c) with the debug harness: the hint is against the previous SEND (a dropped picture included), and every superblock the
     encoder reports as a repeat is, in the decode, a repeat of the reference and has the reference's source.
"""
import os, re, subprocess, sys, tempfile

stock, new = sys.argv[1], sys.argv[2]
debug = sys.argv[3] if len(sys.argv) > 3 else None
here = os.path.dirname(os.path.abspath(__file__))
fails = 0


def run(exe, limit, mode, n, kbps, scene, env=None):
    out = subprocess.run([exe, str(limit), mode, str(n), str(kbps), "11", scene], capture_output=True, text=True,
                         env={**os.environ, **(env or {})})
    return out.stdout, out.stderr


def parse(text):
    queued = [(int(m[0]), int(m[1]), int(m[2])) for m in re.findall(r"queued fid=(\d+) pts=(\d+) key=(\d)", text)]
    packets = [(int(m[0]), int(m[1])) for m in re.findall(r"packet pts=(\d+) key=(\d)", text)]
    skips = [int(m) for m in re.findall(r"skip fid=(\d+)", text)]
    return queued, packets, skips


def check(ok, what):
    global fails
    if not ok:
        fails += 1
    print(("PASS " if ok else "FAIL ") + what)


for scene in ("alt", "light"):
    for kbps in (120, 400):
        for limit in (0, 1, 2):
            tag = f"{scene} {kbps}kbit limit {limit}"
            ref, _ = run(stock, limit, "nomap", 48, kbps, scene)
            rq, rp, rs = parse(ref)
            check(len(rq) == len(rp), f"{tag}: stock emits one packet per accepted picture")
            if limit and scene == "alt" and kbps == 120:
                check(len(rs) > 0, f"{tag}: fixture exercises native skip")
            for mode in ("nomap", "allchanged", "truthful"):
                out, _ = run(new, limit, mode, 48, kbps, scene)
                check(out == ref, f"{tag} {mode}: output identical to stock ({len(rs)} skips)")
            out, _ = run(new, limit, "truthful_skip", 48, kbps, scene)
            q, p, s = parse(out)
            ok = [(pts, key) for _, pts, key in q] == p
            run_len = best = 0
            for f in range(1, 49):
                run_len = run_len + 1 if f in s else 0
                best = max(best, run_len)
            check(ok and (limit == 0 or best <= limit) and len(q) + len(s) == 48,
                  f"{tag} truthful_skip: packets equal accepted pictures in order with keys, at most {limit} consecutive skips")

if debug:
    verify = os.path.join(here, "verify_decode.py")
    for kbps in (120, 400):
        for limit in (1, 2):
            with tempfile.TemporaryDirectory() as d:
                env = {"NS_SRC": d + "/src.yuv", "NS_OBU": d + "/o.obu", "UBDBG": "1"}
                out, err = run(debug, limit, "truthful_skip", 96, kbps, "light", env)
                q, p, s = parse(out)
                open(d + "/dbg.log", "w").write(err)
                subprocess.run(["dav1d", "-q", "--demuxer", "section5", "-i", d + "/o.obu", "-o", d + "/dec.yuv"], check=True)
                v = subprocess.run([sys.executable, verify, "640", "480", str(len(p)), d + "/src.yuv", d + "/dec.yuv",
                                    d + "/dbg.log"], capture_output=True, text=True).stdout
                m = re.search(r"encoder-reported repeated superblocks: (\d+), not equal to their reference in the decode: (\d+)", v)
                check(bool(m) and int(m[1]) > 0 and int(m[2]) == 0 and len(s) > 0,
                      f"contract light {kbps}kbit limit {limit}: {m[1] if m else '?'} repeats across {len(s)} native skips, "
                      f"{m[2] if m else '?'} differ from their reference")
print("FAILURES:", fails)
sys.exit(1 if fails else 0)
