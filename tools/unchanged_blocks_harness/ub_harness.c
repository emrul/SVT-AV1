/*
 * Test driver for EbBufferHeaderType::unchanged_blocks.
 *
 * Generates a synthetic I420 sequence, encodes it with low-delay real-time settings through the public API and
 * writes the bitstream (raw OBUs) and the per-frame packet sizes. The sequence can be sent without a hint, with
 * a hint that marks every block changed, with a truthful hint (exact comparison with the previous picture, with
 * or without allowing repeat coding), or with a deliberately false hint.
 *
 * Build against a library that has the field with -DUB_HAVE_FIELD; without it only `nomap` is available, which
 * lets the same driver produce the stock reference stream.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <time.h>
#include "EbSvtAv1Enc.h"

static double now_ms(void) {
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return t.tv_sec * 1e3 + t.tv_nsec / 1e6;
}

static uint32_t lcg = 1;
static uint32_t rnd(void) {
    lcg = lcg * 1664525u + 1013904223u;
    return lcg >> 8;
}

typedef struct {
    int      w, h;
    uint8_t *y, *u, *v; // current
    uint8_t *base_y, *base_u, *base_v; // 2x tall background for scrolling
} Gen;

static void make_base(Gen* g) {
    const int cw = (g->w + 1) / 2, ch = (g->h + 1) / 2;
    const int bh = g->h * 2, bch = ch * 2;
    g->base_y = malloc((size_t)g->w * bh);
    g->base_u = malloc((size_t)cw * bch);
    g->base_v = malloc((size_t)cw * bch);
    lcg = 12345;
    // smooth gradient plus blocky "text" so inter prediction has something to do
    for (int y = 0; y < bh; y++) {
        for (int x = 0; x < g->w; x++) {
            int val = 40 + (x * 90) / g->w + (y * 40) / bh;
            if (((x / 8) + (y / 12)) % 5 == 0 && ((x * 7 + y * 13) % 11) < 6) {
                val = 220 - ((x * 3 + y) % 50);
            }
            g->base_y[(size_t)y * g->w + x] = (uint8_t)val;
        }
    }
    for (int y = 0; y < bch; y++) {
        for (int x = 0; x < cw; x++) {
            g->base_u[(size_t)y * cw + x] = (uint8_t)(110 + ((x / 16 + y / 16) % 4) * 6);
            g->base_v[(size_t)y * cw + x] = (uint8_t)(140 - ((x / 16 + y / 24) % 3) * 8);
        }
    }
}

static void fill_noise(uint8_t* p, size_t n) {
    for (size_t i = 0; i < n; i++) {
        p[i] = (uint8_t)rnd();
    }
}

static void gen_frame(Gen* g, const char* scene, int f) {
    const int w = g->w, h = g->h, cw = (w + 1) / 2, ch = (h + 1) / 2;
    int       off = 0; // scroll offset in luma rows (even)
    if (!strcmp(scene, "scroll")) {
        off = (f * 4) % h;
    }
    memcpy(g->y, g->base_y + (size_t)off * w, (size_t)w * h);
    memcpy(g->u, g->base_u + (size_t)(off / 2) * cw, (size_t)cw * ch);
    memcpy(g->v, g->base_v + (size_t)(off / 2) * cw, (size_t)cw * ch);
    if (!strcmp(scene, "full")) {
        lcg = 777 + f;
        fill_noise(g->y, (size_t)w * h);
        fill_noise(g->u, (size_t)cw * ch);
        fill_noise(g->v, (size_t)cw * ch);
    } else if (!strcmp(scene, "box") || !strcmp(scene, "mixed")) {
        // 256x256 box moving across the picture
        const int bw = 256, bhh = 256;
        const int bx = (f * 8) % (w > bw ? w - bw : 1), by = (f * 4) % (h > bhh ? h - bhh : 1);
        for (int y = 0; y < bhh && by + y < h; y++) {
            for (int x = 0; x < bw && bx + x < w; x++) {
                g->y[(size_t)(by + y) * w + bx + x] = (uint8_t)(((x ^ y) & 31) * 6 + (f & 15));
            }
        }
        for (int y = 0; y < bhh / 2 && by / 2 + y < ch; y++) {
            for (int x = 0; x < bw / 2 && bx / 2 + x < cw; x++) {
                g->u[(size_t)(by / 2 + y) * cw + bx / 2 + x] = (uint8_t)(90 + (x & 15));
                g->v[(size_t)(by / 2 + y) * cw + bx / 2 + x] = (uint8_t)(160 - (y & 15));
            }
        }
        if (!strcmp(scene, "mixed")) {
            // blinking 16x16 caret and a small changing "video" area
            if (f & 1) {
                for (int y = 500; y < 516 && y < h; y++) {
                    for (int x = 400; x < 416 && x < w; x++) {
                        g->y[(size_t)y * w + x] = 255;
                    }
                }
            }
            lcg = 99 + f;
            for (int y = 8; y < 8 + 96 && y < h; y++) {
                for (int x = w - 200; x < w - 8 && x > 0; x++) {
                    g->y[(size_t)y * w + x] = (uint8_t)rnd();
                }
            }
        }
    } else if (!strncmp(scene, "pulse", 5)) {
        // a 192x192 region that changes only every `period` pictures: unchanged from the previous picture in
        // between, but changed since the pictures two and four back
        const int period = atoi(scene + 5);
        lcg = 4242 + f / period;
        for (int y = 256; y < 448 && y < h; y++) {
            for (int x = 320; x < 512 && x < w; x++) {
                g->y[(size_t)y * w + x] = (uint8_t)rnd();
            }
        }
    } else if (!strcmp(scene, "caret")) {
        // still screen with only a small 16x16 caret toggling (nearly everything unchanged)
        if (f & 1) {
            for (int y = 500; y < 516 && y < h; y++) {
                for (int x = 400; x < 416 && x < w; x++) {
                    g->y[(size_t)y * w + x] = 255;
                }
            }
        }
    }
    // "still": the base as is
}

static void truthful_map(const Gen* g, const uint8_t* py, const uint8_t* pu, const uint8_t* pv, uint8_t* map, int bw,
                         int bh) {
    const int w = g->w, h = g->h, cw = (w + 1) / 2, ch = (h + 1) / 2;
    for (int by = 0; by < bh; by++) {
        for (int bx = 0; bx < bw; bx++) {
            int same = 1;
            for (int y = by * 16; y < by * 16 + 16 && y < h && same; y++) {
                const int x0 = bx * 16, x1 = x0 + 16 < w ? x0 + 16 : w;
                same = !memcmp(g->y + (size_t)y * w + x0, py + (size_t)y * w + x0, (size_t)(x1 - x0));
            }
            for (int y = by * 8; y < by * 8 + 8 && y < ch && same; y++) {
                const int x0 = bx * 8, x1 = x0 + 8 < cw ? x0 + 8 : cw;
                same = !memcmp(g->u + (size_t)y * cw + x0, pu + (size_t)y * cw + x0, (size_t)(x1 - x0)) &&
                    !memcmp(g->v + (size_t)y * cw + x0, pv + (size_t)y * cw + x0, (size_t)(x1 - x0));
            }
            map[by * bw + bx] = (uint8_t)same;
        }
    }
}

static int drain(EbComponentType* h, FILE* out, FILE* sizes, int* frames, int block) {
    for (;;) {
        EbBufferHeaderType* pkt = NULL;
        EbErrorType         e   = svt_av1_enc_get_packet(h, &pkt, block ? 1 : 0);
        if (e == EB_NoErrorEmptyQueue || !pkt) {
            return 0;
        }
        if (e != EB_ErrorNone) {
            fprintf(stderr, "get_packet error %x\n", (unsigned)e);
            return -1;
        }
        if (pkt->n_filled_len) {
            fwrite(pkt->p_buffer, 1, pkt->n_filled_len, out);
            fprintf(sizes, "%d %u\n", *frames, pkt->n_filled_len);
            (*frames)++;
        }
        const int eos = pkt->flags & EB_BUFFERFLAG_EOS;
        svt_av1_enc_release_out_buffer(&pkt);
        if (eos) {
            return 1;
        }
        if (!block) {
            return 0;
        }
    }
}

int main(int argc, char** argv) {
    int         w = 1920, h = 1080, n = 60, tbr = 24000, crf_like = 0, maxskip = 0, lp = 1, dropped = 0, preset = 11, rtc = 1;
    const char *scene = "still", *mode = "nomap", *outp = "out.obu", *sizesp = "sizes.txt", *srcp = NULL;
    for (int i = 1; i + 1 < argc; i += 2) {
        if (!strcmp(argv[i], "-w")) w = atoi(argv[i + 1]);
        else if (!strcmp(argv[i], "-h")) h = atoi(argv[i + 1]);
        else if (!strcmp(argv[i], "-n")) n = atoi(argv[i + 1]);
        else if (!strcmp(argv[i], "-scene")) scene = argv[i + 1];
        else if (!strcmp(argv[i], "-mode")) mode = argv[i + 1];
        else if (!strcmp(argv[i], "-o")) outp = argv[i + 1];
        else if (!strcmp(argv[i], "-sizes")) sizesp = argv[i + 1];
        else if (!strcmp(argv[i], "-src")) srcp = argv[i + 1];
        else if (!strcmp(argv[i], "-tbr")) tbr = atoi(argv[i + 1]);
        else if (!strcmp(argv[i], "-qp")) crf_like = atoi(argv[i + 1]);
        else if (!strcmp(argv[i], "-maxskip")) maxskip = atoi(argv[i + 1]); // rate-control frame skipping
        else if (!strcmp(argv[i], "-lp")) lp = atoi(argv[i + 1]); // level of parallelism
        else if (!strcmp(argv[i], "-preset")) preset = atoi(argv[i + 1]);
        else if (!strcmp(argv[i], "-rtc")) rtc = atoi(argv[i + 1]);
        else { fprintf(stderr, "bad arg %s\n", argv[i]); return 2; }
    }
    (void)crf_like;
    const int cw = (w + 1) / 2, ch = (h + 1) / 2;
    const int bw = (w + 15) / 16, bh = (h + 15) / 16;

    EbComponentType*          handle = NULL;
    EbSvtAv1EncConfiguration cfg;
    if (svt_av1_enc_init_handle(&handle, &cfg) != EB_ErrorNone) return 1;
    cfg.source_width          = w;
    cfg.source_height         = h;
    cfg.enc_mode              = preset;
    cfg.rtc                   = rtc;
    cfg.pred_structure        = LOW_DELAY;
    cfg.rate_control_mode     = SVT_AV1_RC_MODE_CBR;
    cfg.target_bit_rate       = tbr * 1000;
    cfg.min_qp_allowed        = 8;
    cfg.max_qp_allowed        = 63;
    cfg.level_of_parallelism  = lp;
    cfg.max_allowed_consecutive_frames_skips = maxskip;
    cfg.intra_period_length   = -1;
    cfg.frame_rate_numerator  = 60;
    cfg.frame_rate_denominator = 1;
    cfg.encoder_bit_depth     = 8;
    if (svt_av1_enc_set_parameter(handle, &cfg) != EB_ErrorNone) { fprintf(stderr, "set_parameter failed\n"); return 1; }
    if (svt_av1_enc_init(handle) != EB_ErrorNone) { fprintf(stderr, "init failed\n"); return 1; }
    FILE* out   = fopen(outp, "wb");
    FILE* sizes = fopen(sizesp, "w");
    FILE* src   = srcp ? fopen(srcp, "wb") : NULL;

    Gen g = {w, h};
    g.y = malloc((size_t)w * h); g.u = malloc((size_t)cw * ch); g.v = malloc((size_t)cw * ch);
    uint8_t* py = malloc((size_t)w * h); uint8_t* pu = malloc((size_t)cw * ch); uint8_t* pv = malloc((size_t)cw * ch);
    make_base(&g);
    uint8_t* map = malloc((size_t)bw * bh);
    int frames = 0;
    double send_ms = 0, total_ms = 0;

    for (int f = 0; f < n; f++) {
        gen_frame(&g, scene, f);
        EbSvtIOFormat io = {.luma = g.y, .cb = g.u, .cr = g.v, .y_stride = w, .cb_stride = cw, .cr_stride = cw};
        EbBufferHeaderType in;
        memset(&in, 0, sizeof(in));
        in.size         = sizeof(in);
        in.p_buffer     = (uint8_t*)&io;
        in.n_filled_len = w * h + 2 * cw * ch;
        in.pts          = f;
        in.pic_type     = EB_AV1_INVALID_PICTURE;
#ifdef UB_HAVE_FIELD
        if (strcmp(mode, "nomap") && f > 0) {
            if (!strcmp(mode, "allchanged")) {
                memset(map, 0, (size_t)bw * bh);
            } else if (!strncmp(mode, "truthful", 8)) {
                truthful_map(&g, py, pu, pv, map, bw, bh);
            } else if (!strncmp(mode, "false", 5)) {
                for (int i = 0; i < bw * bh; i++) map[i] = (uint8_t)((rnd() & 3) != 0);
            }
            in.unchanged_blocks       = map;
            in.unchanged_blocks_flags = strstr(mode, "skip") ? EB_UNCHANGED_BLOCKS_ALLOW_REPEAT_CODING : 0;
        }
#else
        if (strcmp(mode, "nomap")) { fprintf(stderr, "mode needs UB_HAVE_FIELD\n"); return 2; }
#endif
        memcpy(py, g.y, (size_t)w * h); memcpy(pu, g.u, (size_t)cw * ch); memcpy(pv, g.v, (size_t)cw * ch);
        const double t0 = now_ms();
        EbErrorType e = svt_av1_enc_send_picture(handle, &in);
        send_ms += now_ms() - t0;
        if (e == EB_NoErrorFrameSkipped) {
            dropped++; // dropped by rate control: the hint of the next picture is still relative to this one
        } else if (src) {
            fwrite(g.y, 1, (size_t)w * h, src); fwrite(g.u, 1, (size_t)cw * ch, src); fwrite(g.v, 1, (size_t)cw * ch, src);
        }
        if (e != EB_ErrorNone && e != EB_NoErrorFrameSkipped) { fprintf(stderr, "send_picture %d: %x\n", f, (unsigned)e); return 1; }
        if (e == EB_ErrorNone && drain(handle, out, sizes, &frames, 0) < 0) return 1; // a dropped picture yields no packet
        total_ms += now_ms() - t0;
    }
    EbBufferHeaderType eos;
    memset(&eos, 0, sizeof(eos));
    eos.size = sizeof(eos); eos.flags = EB_BUFFERFLAG_EOS; eos.pic_type = EB_AV1_INVALID_PICTURE;
    svt_av1_enc_send_picture(handle, &eos);
    drain(handle, out, sizes, &frames, 1);
    fclose(out); fclose(sizes); if (src) fclose(src);
    svt_av1_enc_deinit(handle);
    svt_av1_enc_deinit_handle(handle);
    printf("frames=%d dropped=%d send_picture_ms=%.1f send+packet_ms=%.1f\n", frames, dropped, send_ms, total_ms);
    return frames + dropped == n ? 0 : 3;
}
