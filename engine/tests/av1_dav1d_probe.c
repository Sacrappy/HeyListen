/* Copyright (C) 2026 Sacrappy
   A game-free check that the FFmpeg the Windows build links decodes AV1 through libdav1d: opens the decoder by name
   (avcodec_find_decoder_by_name("libdav1d"), as host/nn_video.c does), and decodes AV1 pictures made here, from nothing of the
   game: a sequence header and key frames whose tile data is pseudo-random bytes (an AV1 decoder reads any bytes as symbols,
   so each picture is noise, dense in coefficients: the time it takes is an upper bound for a real picture of that size, not its
   measure).
   usage: av1_dav1d_probe [width height frames threads]   (default 64x64, 8 pictures, 2 threads)
   Prints one line, "av1 probe: ok ...", and exits 0; exit 1 with the reason on any failure. */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <windows.h>
#include <libavcodec/avcodec.h>
#include <libavutil/frame.h>

typedef struct { uint8_t *p; size_t n, cap; int bit; } Bits;
static void put_bit(Bits *b, int v) {
    if (b->bit == 0) {
        if (b->n == b->cap) b->p = (uint8_t *)realloc(b->p, b->cap = b->cap ? b->cap * 2 : 64);
        b->p[b->n++] = 0;
    }
    if (v) b->p[b->n - 1] |= (uint8_t)(0x80 >> b->bit);
    b->bit = (b->bit + 1) & 7;
}
static void put_bits(Bits *b, uint32_t v, int n) { while (n-- > 0) put_bit(b, (v >> n) & 1); }
static void append(Bits *b, const uint8_t *d, size_t n) {   /* byte aligned */
    while (b->n + n > b->cap) b->p = (uint8_t *)realloc(b->p, b->cap = b->cap ? b->cap * 2 : 64);
    memcpy(b->p + b->n, d, n), b->n += n, b->bit = 0;
}
static int tile_log2(int blk, int target) { int k = 0; while ((blk << k) < target) k++; return k; }
static size_t leb128(uint8_t *o, size_t v) { size_t n = 0; do { uint8_t c = v & 0x7f; v >>= 7; o[n++] = c | (v ? 0x80 : 0); } while (v); return n; }
static void put_obu(Bits *out, int type, const uint8_t *payload, size_t n) {   /* (payload NULL: n is 0) */
    uint8_t h[16];
    h[0] = (uint8_t)(type << 3 | 2);   /* has_size_field */
    size_t k = 1 + leb128(h + 1, n);
    append(out, h, k);
    if (n) append(out, payload, n);
}
static uint32_t rng_state = 12345;
static uint32_t rng(void) { rng_state = rng_state * 1664525u + 1013904223u; return rng_state >> 8; }

/* the sequence header: profile 0, 8 bits, 4:2:0, 64x64 superblocks, no order hints, CDEF, restoration, superres or film grain */
static void seq_header(Bits *o, int w, int h) {
    Bits b = {0};
    put_bits(&b, 0, 3), put_bits(&b, 0, 1), put_bits(&b, 0, 1);   /* profile, still_picture, reduced_still_picture_header */
    put_bits(&b, 0, 1), put_bits(&b, 0, 1);                        /* timing_info_present, initial_display_delay_present */
    put_bits(&b, 0, 5), put_bits(&b, 0, 12), put_bits(&b, 8, 5), put_bits(&b, 0, 1);   /* 1 operating point: idc 0, level 4.0, tier 0 */
    put_bits(&b, 15, 4), put_bits(&b, 15, 4);                      /* frame size fields: 16 bits each */
    put_bits(&b, (uint32_t)w - 1, 16), put_bits(&b, (uint32_t)h - 1, 16);
    put_bits(&b, 0, 1);                                            /* frame_id_numbers_present */
    put_bits(&b, 0, 1), put_bits(&b, 0, 1), put_bits(&b, 0, 1);    /* 128x128 sb, filter intra, intra edge */
    put_bits(&b, 0, 1), put_bits(&b, 0, 1), put_bits(&b, 0, 1), put_bits(&b, 0, 1);   /* interintra, masked, warped, dual filter */
    put_bits(&b, 0, 1);                                            /* enable_order_hint */
    put_bits(&b, 0, 1), put_bits(&b, 0, 1);                        /* seq_choose_screen_content_tools 0, seq_force_screen_content_tools 0 */
    put_bits(&b, 0, 1), put_bits(&b, 0, 1), put_bits(&b, 0, 1);    /* superres, cdef, restoration */
    put_bits(&b, 0, 1), put_bits(&b, 0, 1), put_bits(&b, 0, 1);    /* high_bitdepth, mono_chrome, color_description_present */
    put_bits(&b, 0, 1), put_bits(&b, 0, 2), put_bits(&b, 0, 1);    /* color_range, chroma_sample_position, separate_uv_delta_q */
    put_bits(&b, 0, 1);                                            /* film_grain_params_present */
    put_bit(&b, 1);                                                /* trailing bits */
    while (b.bit) put_bit(&b, 0);
    put_obu(o, 1, b.p, b.n);
    free(b.p);
}
/* a key frame (OBU_FRAME): its header, then the tile data (one tile: no size field) */
static void key_frame(Bits *o, int w, int h) {
    Bits b = {0};
    put_bits(&b, 0, 1);                      /* show_existing_frame */
    put_bits(&b, 0, 2), put_bits(&b, 1, 1);  /* KEY_FRAME, show_frame */
    put_bits(&b, 0, 1);                      /* disable_cdf_update */
    put_bits(&b, 0, 1);                      /* frame_size_override_flag */
    put_bits(&b, 0, 1);                      /* render_and_frame_size_different */
    put_bits(&b, 1, 1);                      /* disable_frame_end_update_cdf */
    /* tile_info: uniform spacing, one tile (no increments: the bit that would add a column or a row is 0) */
    const int sb_cols = (w + 63) >> 6, sb_rows = (h + 63) >> 6;
    put_bits(&b, 1, 1);
    if (tile_log2(1, sb_cols < 64 ? sb_cols : 64) > 0) put_bits(&b, 0, 1);
    if (tile_log2(1, sb_rows < 64 ? sb_rows : 64) > 0) put_bits(&b, 0, 1);
    put_bits(&b, 90, 8);                     /* base_q_idx */
    put_bits(&b, 0, 1), put_bits(&b, 0, 1), put_bits(&b, 0, 1);   /* delta_q: y dc, u dc, u ac */
    put_bits(&b, 0, 1);                      /* using_qmatrix */
    put_bits(&b, 0, 1);                      /* segmentation_enabled */
    put_bits(&b, 0, 1);                      /* delta_q_present */
    put_bits(&b, 0, 6), put_bits(&b, 0, 6), put_bits(&b, 0, 3), put_bits(&b, 0, 1);   /* loop filter levels 0, 0, sharpness, deltas off */
    put_bits(&b, 1, 1);                      /* tx_mode_select */
    put_bits(&b, 0, 1);                      /* reduced_tx_set */
    while (b.bit) put_bit(&b, 0);            /* byte_alignment */
    const size_t tile = (size_t)w * h / 6 + 64;
    for (size_t i = 0; i < tile; i++) {
        const uint8_t v = (uint8_t)rng();
        append(&b, &v, 1);
    }
    put_obu(o, 6, b.p, b.n);
    free(b.p);
}

int main(int argc, char **argv) {
    const int w = argc > 2 ? atoi(argv[1]) : 64, h = argc > 2 ? atoi(argv[2]) : 64, frames = argc > 3 ? atoi(argv[3]) : 8;
    const int threads = argc > 4 ? atoi(argv[4]) : 2;
    if (w < 16 || h < 16 || w > 4096 || h > 2304 || frames < 1) return fprintf(stderr, "av1 probe: bad size\n"), 1;
    const AVCodec *byname = avcodec_find_decoder_by_name("libdav1d");
    if (!byname) return fprintf(stderr, "av1 probe: FAIL: avcodec_find_decoder_by_name(\"libdav1d\") found nothing: this FFmpeg has no dav1d\n"), 1;
    const AVCodec *byid = avcodec_find_decoder(AV_CODEC_ID_AV1);
    if (!byid || strcmp(byid->name, "libdav1d"))
        return fprintf(stderr, "av1 probe: FAIL: avcodec_find_decoder(AV1) is %s, not libdav1d\n", byid ? byid->name : "nothing"), 1;
    AVCodecContext *ctx = avcodec_alloc_context3(byname);
    ctx->thread_count = threads;
    if (avcodec_open2(ctx, byname, NULL) < 0) return fprintf(stderr, "av1 probe: FAIL: avcodec_open2\n"), 1;
    AVPacket *pkt = av_packet_alloc();
    AVFrame *fr = av_frame_alloc();
    int got = 0, bad = 0;
    double decode_ms = 0, worst = 0;
    LARGE_INTEGER f, t0, t1;
    QueryPerformanceFrequency(&f);
    for (int i = 0; i <= frames; i++) {   /* (the last round only flushes) */
        Bits tu = {0};
        if (i < frames) {
            put_obu(&tu, 2, NULL, 0);   /* temporal delimiter */
            if (i == 0) seq_header(&tu, w, h);
            key_frame(&tu, w, h);
        }
        QueryPerformanceCounter(&t0);
        int r = 0;
        if (i < frames) {
            if (av_new_packet(pkt, (int)tu.n) < 0) return 1;
            memcpy(pkt->data, tu.p, tu.n), pkt->pts = i;
            r = avcodec_send_packet(ctx, pkt);
            av_packet_unref(pkt);
        } else r = avcodec_send_packet(ctx, NULL);
        if (r < 0) return fprintf(stderr, "av1 probe: FAIL: send_packet %d (picture %d)\n", r, i), 1;
        while (avcodec_receive_frame(ctx, fr) == 0) {
            if (fr->width != w || fr->height != h || fr->format != AV_PIX_FMT_YUV420P) bad++;
            got++;
            av_frame_unref(fr);
        }
        QueryPerformanceCounter(&t1);
        const double ms = (double)(t1.QuadPart - t0.QuadPart) * 1000.0 / (double)f.QuadPart;
        decode_ms += ms;
        if (ms > worst) worst = ms;
        free(tu.p);
    }
    if (got != frames || bad)
        return fprintf(stderr, "av1 probe: FAIL: %d of %d pictures out, %d with another size or format\n", got, frames, bad), 1;
    printf("av1 probe: ok: %s decoded %d pictures %dx%d yuv420p, %d threads, noise data: %.2f ms a picture on average, %.2f at most\n",
           byname->name, got, w, h, threads, decode_ms / frames, worst);
    return 0;
}
