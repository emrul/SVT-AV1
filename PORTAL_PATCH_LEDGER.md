# Portal patch ledger (branch portal/constant-blocks, base 4.3.1 pin 462771f87)

Our own implementation. Local gate results: Mac arm64, RTC low delay preset 11,
CBR 24 Mbps, QP 8-63, lp 1 unless stated. Timings are "Mac, not K2".

## 1. 3fb38e7 API: per-picture unchanged-blocks hint; copy only changed blocks of the input
- What: `unchanged_blocks` / `unchanged_blocks_flags` appended to `EbBufferHeaderType` (read only if `size`
  covers them). `svt_av1_enc_send_picture` copies only blocks changed since the previous picture, plus blocks stale
  in that pooled buffer; whole copy for new/resized buffers, no hint, other grid, 10-bit, non-4:2:0, and unsupported
  configurations. Per-16x16 consecutive-unchanged run counts are carried to the picture parent (used by 2).
- Why: the input copy of a mostly static screen is mostly redundant.
- Byte-identical: yes, with no hint, an all-changed hint, and a truthful hint (54/54 vs stock; lp 4 and 6 too).
  A false hint may change output (no crash: AddressSanitizer, 48 runs, 0 reports).
- Local timing: copy-only is within noise of stock on Mac (the copy is a small part of the encode there).
- Upstream: candidate. Versioned by header size, no Portal-specific assumptions. Ours-only parts: none.

## 2. 3c25aba Code unchanged superblocks as a repeat of their reference through the existing bypasses
- What: with `EB_UNCHANGED_BLOCKS_ALLOW_REPEAT_CODING`, a complete 64x64 SB whose blocks are unchanged since the
  list-0 reference takes the ME static-SB bypass and light PD1's single GLOBALMV candidate with no transform.
  Guards: reference distance (per-block run >= picture_number - ref POC, reset by no hint, grid change, and
  rate-control frame skip), complete SBs only, not base-layer pictures, not SBs at a finer qindex, only light PD1.
- Why: skip the search and transform for blocks nobody changed.
- Byte-identical: NO, by design. Decodes; frame count matches; every reported repeated SB equals its decoded
  reference and its source (0 violations; mutation tests catch a weakened guard); PSNR within 0.04 dB of stock.
- Local results: bytes 1080p still -5.6%, caret -5.4%, box -3.6%, mixed -1.9%; 1366x768 and 1282x722 -0.3..+0.9%.
  Mac encode time (whole, lp 1, 1080p, 240 frames): still -23%, caret -23%, mixed -13%.
- Upstream: candidate in principle, but it adds a new SB-level forced-skip contract (hint must be truthful) that
  upstream may not want; the copy part (1) stands alone. Decision belongs to the owner.

## 3. tools: gate harness for the unchanged-blocks hint
- What: tools/unchanged_blocks_harness (C driver + Python gates). Not in the library build.
- Byte-identical: n/a. Upstream: ours-only (test tooling).
