// Native rate-control frame-skip harness, shaped like the host's test: 640x480, 30 fps, lp 1, RTC low-delay CBR, forced
// keys at pictures 1 and 24, pictures sent one by one and each accepted one's packet taken at once.
//   usage: native_skip_harness <max consecutive skips> <mode> [pictures] [kbit/s] [preset] [scene]
//   scenes: alt (odd pictures noise, even flat; every block changes) and light (one noise picture, then three flat ones
//   carrying a small noise block: most blocks unchanged between sends, drops fall inside the unchanged runs)
//   modes: nomap, allchanged, truthful (map against the previous SEND, dropped or not; repeat off), truthful_skip (repeat on)
// Prints "queued/skip/packet" lines and a SUMMARY. NS_SRC / NS_OBU name files for the accepted pictures' source and the
// packets, for decoding and comparing.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include "EbSvtAv1Enc.h"
#define BS 16
static int W = 640, H = 480;
static void set(EbSvtAv1EncConfiguration* c, const char* k, const char* v) {
    if (svt_av1_enc_parse_parameter(c, k, v)) { fprintf(stderr, "bad %s\n", k); exit(2); }
}
static int blocks_same(const uint8_t* a, const uint8_t* b, int bx, int by) {
    int x = bx * BS, y = by * BS, w = W - x < BS ? W - x : BS, h = H - y < BS ? H - y : BS;
    for (int i = 0; i < h; i++) if (memcmp(a + (y + i) * W + x, b + (y + i) * W + x, w)) return 0;
    int cw = W / 2;
    for (int p = 0; p < 2; p++) {
        const uint8_t *pa = a + W * H + p * (W / 2) * (H / 2), *pb = b + W * H + p * (W / 2) * (H / 2);
        for (int i = 0; i < (h + 1) / 2; i++) if (memcmp(pa + (y / 2 + i) * cw + x / 2, pb + (y / 2 + i) * cw + x / 2, (w + 1) / 2)) return 0;
    }
    return 1;
}
int main(int argc, char** argv) {
    int limit = atoi(argv[1]); const char* mode = argv[2]; int n = argc > 3 ? atoi(argv[3]) : 48; int tbr = argc > 4 ? atoi(argv[4]) : 120;
    int preset = argc > 5 ? atoi(argv[5]) : 11;
    const char* scene = argc > 6 ? argv[6] : "alt";
    const char* srcout = getenv("NS_SRC"); const char* obuout = getenv("NS_OBU");
    FILE* fsrc = srcout ? fopen(srcout, "wb") : NULL; FILE* fobu = obuout ? fopen(obuout, "wb") : NULL;
    size_t fsz = W * H * 3 / 2;
    uint8_t *noisy = malloc(fsz), *flat = malloc(fsz);
    uint32_t word = 0xacdc2211; for (size_t i = 0; i < fsz; i++) { word ^= word << 13; word ^= word >> 17; word ^= word << 5; noisy[i] = (uint8_t)word; }
    memset(flat, 96, fsz);
    EbComponentType* h; EbSvtAv1EncConfiguration c; memset(&c, 0, sizeof c);
    svt_av1_enc_init_handle(&h, &c);
    c.source_width = W; c.source_height = H; c.encoder_bit_depth = 8; c.encoder_color_format = EB_YUV420;
    char b[32]; snprintf(b, 32, "%d", preset); set(&c, "preset", b);
    set(&c, "pred-struct", "1"); set(&c, "scd", "0"); set(&c, "rc", "2"); set(&c, "rtc", "1"); snprintf(b, 32, "%d", tbr); set(&c, "tbr", b);
    set(&c, "fps-num", "30"); set(&c, "fps-denom", "1"); set(&c, "buf-sz", "800"); set(&c, "buf-initial-sz", "600"); set(&c, "buf-optimal-sz", "600");
    set(&c, "lp", "1"); c.intra_period_length = -1; c.max_allowed_consecutive_frames_skips = limit;
    if (svt_av1_enc_set_parameter(h, &c) || svt_av1_enc_init(h)) return 2;
    int use_map = strcmp(mode, "nomap") != 0, rep = !strcmp(mode, "truthful_skip");
    int bw = (W + 15) / 16, bh = (H + 15) / 16; uint8_t* map = malloc(bw * bh);
    uint8_t* prevbuf = malloc(fsz); const uint8_t* prev = NULL; int packets = 0, skips = 0; uint64_t hash = 1469598103934665603ull;
    for (int fid = 1; fid <= n; fid++) {
        const uint8_t* px = (fid % 2 == 0) ? flat : noisy;
        static uint8_t* lightp = NULL;
        if (!strcmp(scene, "light")) {
            if (!lightp) lightp = malloc(fsz);
            if (fid % 4 == 1) { memcpy(lightp, noisy, fsz); }
            else { memset(lightp, 96, W * H); memset(lightp + W * H, 128, fsz - W * H);
                   uint32_t w2 = 777u + fid; int bx = 32 + (fid * 40) % 500, by = 32 + (fid * 24) % 380;
                   // from the second picture of the cycle on, the same block of fresh noise persists for the rest of the cycle
                   int base = (fid - 2) / 4 * 4 + 2; w2 = 777u + base; bx = 32 + (base * 40) % 500; by = 32 + (base * 24) % 380;
                   for (int y = by; y < by + 48; y++) for (int x = bx; x < bx + 48; x++) { w2 ^= w2 << 13; w2 ^= w2 >> 17; w2 ^= w2 << 5; lightp[y * W + x] = (uint8_t)w2; } }
            px = lightp;
        }
        int force = fid == 1 || fid == 24;
        EbSvtIOFormat io; memset(&io, 0, sizeof io);
        io.luma = (uint8_t*)px; io.cb = (uint8_t*)px + W * H; io.cr = io.cb + (W / 2) * (H / 2); io.y_stride = W; io.cb_stride = W / 2; io.cr_stride = W / 2;
        EbBufferHeaderType in; memset(&in, 0, sizeof in);
        in.size = sizeof in; in.p_buffer = (uint8_t*)&io; in.n_filled_len = fsz; in.n_alloc_len = fsz; in.pts = (uint64_t)fid * 33333;
        in.pic_type = force ? EB_AV1_KEY_PICTURE : EB_AV1_INVALID_PICTURE;
#ifdef UB_HAVE_FIELD
        if (use_map && prev) {
            for (int by = 0; by < bh; by++) for (int bx = 0; bx < bw; bx++) map[by * bw + bx] = (!strcmp(mode, "allchanged")) ? 0 : blocks_same(px, prev, bx, by);
            in.unchanged_blocks = map; in.unchanged_blocks_flags = rep ? EB_UNCHANGED_BLOCKS_ALLOW_REPEAT_CODING : 0;
        }
#endif
        EbErrorType e = svt_av1_enc_send_picture(h, &in);
        memcpy(prevbuf, px, fsz); prev = prevbuf; // the host's contract: relative to the previous SEND, dropped or not
        if (e == EB_NoErrorFrameSkipped) { skips++; printf("skip fid=%d\n", fid); continue; }
        if (e) { fprintf(stderr, "send err %x\n", e); return 1; }
        printf("queued fid=%d pts=%llu key=%d\n", fid, (unsigned long long)in.pts, force);
        if (fsrc) fwrite(px, 1, fsz, fsrc);
        EbBufferHeaderType* pkt = NULL;
        if (svt_av1_enc_get_packet(h, &pkt, 0) == EB_ErrorNone && pkt) {
            if (pkt->n_filled_len) { packets++; if (fobu) fwrite(pkt->p_buffer, 1, pkt->n_filled_len, fobu); for (uint32_t i = 0; i < pkt->n_filled_len; i++) hash = (hash ^ pkt->p_buffer[i]) * 1099511628211ull;
                printf("packet pts=%llu key=%d len=%u\n", (unsigned long long)pkt->pts, pkt->pic_type == EB_AV1_KEY_PICTURE, pkt->n_filled_len); }
            svt_av1_enc_release_out_buffer(&pkt);
        }
    }
    EbBufferHeaderType eos; memset(&eos, 0, sizeof eos); eos.size = sizeof eos; eos.flags = EB_BUFFERFLAG_EOS;
    svt_av1_enc_send_picture(h, &eos);
    for (;;) { EbBufferHeaderType* pkt = NULL; EbErrorType e = svt_av1_enc_get_packet(h, &pkt, 1); if (e != EB_ErrorNone || !pkt) break;
        int last = pkt->flags & EB_BUFFERFLAG_EOS;
        if (pkt->n_filled_len) { packets++; if (fobu) fwrite(pkt->p_buffer, 1, pkt->n_filled_len, fobu); for (uint32_t i = 0; i < pkt->n_filled_len; i++) hash = (hash ^ pkt->p_buffer[i]) * 1099511628211ull;
            printf("packet pts=%llu key=%d len=%u\n", (unsigned long long)pkt->pts, pkt->pic_type == EB_AV1_KEY_PICTURE, pkt->n_filled_len); }
        svt_av1_enc_release_out_buffer(&pkt); if (last) break; }
    printf("SUMMARY packets=%d skips=%d hash=%016llx\n", packets, skips, (unsigned long long)hash);
    return 0;
}
