Gate harness for the unchanged-blocks hint (not part of the library build).
Build ub_harness.c against a stock lib (no -DUB_HAVE_FIELD) and against this lib (-DUB_HAVE_FIELD), then:
  run_gates.py <stock-harness> <new-harness> <workdir> [--skip-gates]
      a no hint / b all-changed / c truthful hint without the flag: bit-for-bit vs stock; d false hint: no crash
  run_skip_checks.py <stock-harness> <new-harness> <workdir>   encode with repeat coding, decode with dav1d, verify
  verify_decode.py W H N src.yuv dec.yuv [debug.log]           frame count, PSNR, repeat-vs-reference check
  run_native_skip.py <stock> <new> [<debug>]                   native rate-control frame skip (limits 0/1/2, two bitrates, two
      scenes): no hint / all-changed / truthful-without-flag identical to stock; repeat coding keeps one packet per accepted
      picture; with the debug build, repeats across native skips equal their reference (hint is against the previous SEND).
      Build native_skip_harness.c like ub_harness.c (stock: no -DUB_HAVE_FIELD).
