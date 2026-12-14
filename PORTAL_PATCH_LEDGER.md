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

## 4. 170145e Edge superblocks take the motion-estimation bypass; only complete ones are forced to skip
- What: the predicate is split. `svt_aom_area_repeats_reference(x, y, w, h)` is evaluated over the picture-clipped
  ME block and gates the ME bypass; `svt_aom_b64_is_complete()` gates only the mode-decision forced skip.
- Why: edge superblocks (the 17th row at 1080p, 1350 per 45 pictures) should not run HME and integer ME.
- Byte-identical: output is identical to before on every gate scene. Measured: no change in bytes or Mac time,
  because in RTC an identical block's zero-MV SAD is already under `me_static_b64_th`, so the stock bypass was already
  taken for edge superblocks of static content. The change matters when the SAD would not be small (noise in the
  reference is not possible here, since ME uses source pictures) and in modes without the threshold (commit 5).
- Gate: 1350 edge superblocks bypassed on a still 1080p run; 0 reference mismatches; also with dropped frames.
- Upstream: candidate with 1.

## 5. 567649c The unchanged-blocks ME bypass no longer depends on me_static_b64_th
- What: `me_static_b64_bypass` takes the bypass for a certified block even where `me_static_b64_th == 0` (every
  mode but RTC). The MD forced skip keeps its light-PD1 conditions.
- Why: the API should mean the same thing in any mode.
- Byte-identical: no hint / all-changed / truthful without the flag: yes (non-RTC presets 8 and 10, 12/12). With the
  flag, bytes equal those of commit 4 on these scenes (zero-MV is what ME found anyway).
- Local: non-RTC preset 8 still, 60 frames, Mac, not K2: 842 ms vs 870 ms (without) vs 1011 ms (stock).
- Upstream: candidate with 1.

## 6. PD0 and NSQ search on forced-skip superblocks: proved, not inferred
- `tools/unchanged_blocks_harness/debug_counters.patch` (not applied, `git apply`, env `UBDBG=1`) counts PD0
  executions, depth/NSQ settings and coded blocks on repeat superblocks. 1080p still, 60 frames: 21600 repeat
  superblocks, 0 PD0 runs, every one `skip_pd_pass_0=1 pred_depth_only=1 md_disallow_nsq_search=1
  fixed_partition=1`, 21600 blocks coded (one BLOCK_64X64 each). Non-RTC presets 8 and 10: 14400 repeat superblocks,
  0 PD0 runs, same settings. No code change was needed: the existing `disallow_below_64x64` already drives it.

## 7. 767a4d2 Repeat superblocks also offer NEARESTMV
- Cause of the +20% typing bytes: stock codes 94% of static blocks as NEARESTMV skip at 0.04 bit; GLOBALMV cost 6.07 bits in
  that context. Fix: inject NEARESTMV too when the stack gives the zero vector. Not byte-identical to before (fewer bytes).
## 8. Base-layer repeats at the quantizer floor; 9. no distortion measurement for repeat superblocks
- 8: lifts the base-layer exclusion when picture and reference are at min-qp. 9: bitstream unchanged, removes the variance.
- Mac, 5 reps, SVT-encode CPU vs stock: typing -44%, blink -53%, scroll -13%, video -18%, whole -18%. Upstream: with the others.

## 10. Native frame skip gates (tools only; no library change)
- Reported regression "no hint changes behaviour under native skip" was not in the library: with no hint, all-changed or
  truthful-without-flag the library's packets, pts, key flags and bitstream equal stock under native skip (limits 1, 2).
  Cause: the host enables native skip only if `linked.strip_prefix('v') == Some(SVT_PIN)`; a fork built from a git tree reports
  "v4.3.1-g<sha>", so the host never set max_allowed_consecutive_frames_skips and its fixture saw 0 skips. A tree without .git
  (git archive) reports "v4.3.1" and the host test passes. Contract: the hint is relative to the previous SEND, dropped or not;
  svt_aom_ub_commit marks a dropped picture's changes into every other buffer and restarts the run lengths after it.
- Gate: tools/unchanged_blocks_harness/run_native_skip.py (permanent), mutation (dropped-picture handling removed) gives 490-1120 violations.

## 3. tools: gate harness for the unchanged-blocks hint
- What: tools/unchanged_blocks_harness (C driver + Python gates). Not in the library build.
- Byte-identical: n/a. Upstream: ours-only (test tooling).

## Upstream behaviour kept, not patched: 4.3.1 key-frame recodes (upstream 9675661e)
- What: upstream 9675661e ("rtc: keep the MD rate estimate on for key frames") turns rate_est_level on for every
  key frame, which arms the RTC CBR recode against max_intra_bitrate_pct. Portal sets 600 (host/src/encode_av1.rs).
- Measured (K2 offline replay of the 8 Nov mix, 11 Dec 2026, artifacts/.../phase2/keyframe-recode-20261211/RESULT.md):
  startup, blink and scroll keys recode on every worker; 20-process key CPU 137/146/161 ms stock 4.3.1 vs 75/80/92
  reverted (= 4.3.0). Reverted keys are 3.0/3.8/11.7% larger, QP 8 instead of 9/10/12. Typing and video keys do not
  recode.
- Decision (Emrul, 11 Dec 2026): keep upstream behaviour for now. Smaller keys protect the link at recovery time;
  the extra CPU arrives only with keys.
- Revisit if: constrained-link results (key burst size, post-key stalls, recovery time) or key frequency change
  the trade. Options then: raise Portal's max_intra_bitrate_pct (host setting, no fork change), or revert 9675661e
  here (diverges from upstream; last resort).

## 11. 60891e65 Skip the luma transform and quantizer on provably all-zero residuals in light PD1
- What: at the DCT_DCT light-PD1 site, after the residual kernel, an 8-bit block whose MDS0 full_dist
  is zero and whose residual is confirmed all-zero (row-wise svt_aom_sum_squares_i16) skips the forward
  transform and quantizer. The skip writes the exact eob==0 end state (both coefficient buffers,
  rdoq_rate_qcoeff, eob) and falls into a shared "no luma coefficients" tail that the eob==0 early
  return and the !perform_tx branch now use too (previously three copies). Gated on
  coeff_rate_est_lvl (0 or >= 2), the same condition as the early return it copies. The scan is the
  ground truth; the full_dist==0 test only shrinks the skip set, so exactness does not depend on
  where full_dist came from.
- Why: zero-residual blocks pay a full transform and quantizer for nothing. On the 8 Nov K2 mix,
  9.5% of light-PD1 luma tx blocks are all-zero; 16.5% on the Wikipedia scroll.
- Byte-identical: yes by construction (zero residual -> zero coefficients -> eob 0 under every
  quantizer; zero maps to zero in every forward transform). Hash-equal to the pin on four K2
  recordings at preset 11, at preset 8, multi-threaded (lp unset), and arm64 vs x86 (bit-exact
  across ISAs). Audit builds (per-block eob witness at fixed qp 0-63, qindex 4-255 coverage) had
  0 aborts.
- Measured (K2 replay, Linbox, Dec 2026; artifacts/k2-chrome-decode-stalls-20261204/.../svt-census/
  LEDGER.md entry 7): native cycles -1.1..-1.8%, wall ABBA -0.5..-1.1% on mix/scroll/videowin;
  zero-cost oracle ceiling -2.0..-3.3% (the decision cost is a real share of the win). callgrind Ir
  overstates the saving ~4x (its guest runs AVX2; native runs AVX-512).
- Rebase note: the skip leaves ctx->tx_coeffs->y_buffer stale (the full path writes zeros). No live
  reader today: the only readers that do not write first need tx_search_skip_flag and spatial SSE
  off at MDS3, and nothing sets SSSE_OFF. Re-check on each SVT release for a preset that turns
  spatial SSE off at MDS3.
- Upstream: candidate. Bitstream-identical; review-shaped (static INLINE helper, shared tail, no
  instrumentation). A stronger upstream form puts an SSE==0 test in lpd1_should_perform_tx() and
  saves the residual kernel too; that is a separate change with its own proof.
