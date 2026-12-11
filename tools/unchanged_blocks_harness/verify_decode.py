#!/usr/bin/env python3
"""Decode-side checks of a stream encoded with repeat coding allowed.

usage: verify_decode.py W H N source.yuv decoded.yuv [encoder-debug.log]

 - the decoded file holds N frames (frame count matches the source)
 - per frame, luma PSNR against the source
 - for every complete 64x64 superblock all of whose source blocks are identical to the source of the previous 1, 2,
   3 and 4 pictures ("static for 4"): whether the decoded superblock equals the decoded one of one of those
   pictures exactly (a repeat) - a count, not a failure, since the encoder keeps some superblocks on the regular path
 - with the encoder's debug log (lines `UBDBG pic= sb= B=1 d=`), every superblock it reports as repeated equals,
   plane for plane, the decoded superblock `d` pictures back AND its source is the source of the picture `d` back
   (numbering the pictures the encoder coded); this one is a pass/fail
"""
import re, sys
import numpy as np

w, h, n = int(sys.argv[1]), int(sys.argv[2]), int(sys.argv[3])
cw, ch = (w + 1) // 2, (h + 1) // 2
fsz = w * h + 2 * cw * ch


def load(path):
    a = np.fromfile(path, dtype=np.uint8)
    return a


src, dec = load(sys.argv[4]), load(sys.argv[5])
nd = dec.size // fsz
print(f"decoded frames {nd}, source frames {src.size // fsz}")
ok = nd == n and src.size // fsz == n  # n = pictures the encoder coded


def planes(a, f):
    o = f * fsz
    y = a[o:o + w * h].reshape(h, w)
    u = a[o + w * h:o + w * h + cw * ch].reshape(ch, cw)
    v = a[o + w * h + cw * ch:o + fsz].reshape(ch, cw)
    return y, u, v


def sb_eq(fa, fb, bx, by):
    pa, pb = planes(dec, fa), planes(dec, fb)
    for k, (s, sh) in enumerate(((64, 0), (32, 1), (32, 1))):
        x, y = bx * s, by * s
        if not np.array_equal(pa[k][y:y + s, x:x + s], pb[k][y:y + s, x:x + s]):
            return False
    return True


def src_sb_eq(fa, fb, bx, by):
    pa, pb = planes(src, fa), planes(src, fb)
    for k, s in enumerate((64, 32, 32)):
        x, y = bx * s, by * s
        if not np.array_equal(pa[k][y:y + s, x:x + s], pb[k][y:y + s, x:x + s]):
            return False
    return True


def psnr(a, b):
    d = a.astype(np.int32) - b.astype(np.int32)
    m = float((d * d).mean())
    return 99.0 if m == 0 else 10 * np.log10(255 * 255 / m)


ps = [psnr(planes(src, f)[0], planes(dec, f)[0]) for f in range(min(n, nd))]
print("luma PSNR min %.2f mean %.2f" % (min(ps), sum(ps) / len(ps)))
if "-v" in sys.argv:
    print("per frame:", " ".join("%.1f" % x for x in ps))

sbw, sbh = w // 64, h // 64  # complete superblocks
static_sbs = repeated = 0
for f in range(4, min(n, nd)):
    same = np.ones((sbh, sbw), dtype=bool)
    for k in range(1, 5):
        for pl, s in zip(range(3), (64, 32, 32)):
            a, b = planes(src, f)[pl], planes(src, f - k)[pl]
            for by in range(sbh):
                for bx in range(sbw):
                    if same[by, bx] and not np.array_equal(a[by * s:(by + 1) * s, bx * s:(bx + 1) * s],
                                                             b[by * s:(by + 1) * s, bx * s:(bx + 1) * s]):
                        same[by, bx] = False
    for by in range(sbh):
        for bx in range(sbw):
            if same[by, bx]:
                static_sbs += 1
                if any(sb_eq(f, f - k, bx, by) for k in range(1, 5)):
                    repeated += 1
print(f"superblocks static for 4 pictures: {static_sbs}, decoded as an exact repeat of a picture 1..4 back: {repeated}")

if len(sys.argv) > 6:
    sbs_per_row = (w + 63) // 64
    checked = bad = 0
    for line in open(sys.argv[6]):
        m = re.search(r"UBDBG pic=(\d+) .* sb=(\d+) .*B=1 .* d=(\d+)", line)
        if not m:
            continue
        f, sb, d = map(int, m.groups())
        checked += 1
        bx, by = sb % sbs_per_row, sb // sbs_per_row
        if not (f - d >= 0 and sb_eq(f, f - d, bx, by) and src_sb_eq(f, f - d, bx, by)):
            bad += 1
    print(f"encoder-reported repeated superblocks: {checked}, not equal to their reference in the decode: {bad}")
    ok = ok and bad == 0
sys.exit(0 if ok else 1)
