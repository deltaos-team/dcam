/* ΔOS Video - colour signalling fix for a finished MP4 clip.
 * The 808 encoder writes full-range (0..255) BT.601 video but its H.264 SPS says video_full_range_flag=0 with no colour
 * description, so players treat it as limited range and crush blacks / clip whites. This rewrites the SPS inside the
 * avcC box: video_signal_type_present=1, video_format=5, full_range=1, colour description 1/1/6 (primaries BT.709,
 * transfer BT.709, matrix BT.601 - the same values as ffmpeg's h264_metadata fix). No picture data is touched.
 * Only done when the file is laid out the way the camcorder writes it (moov is the last top-level box, one avc1 track,
 * one SPS, SPS has a VUI); anything else is left alone. Plain C (stdio) so the same file is tested on the build host.
 * Return: 0 patched, 1 already full range, negative = not touched (reason code). */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include "rangefix.h"

typedef struct { const unsigned char *d; int nbits; int pos; int err; } BR;
static int rb(BR *b) { if (b->pos >= b->nbits) { b->err = 1; return 0; } { int v = (b->d[b->pos >> 3] >> (7 - (b->pos & 7))) & 1; b->pos++; return v; } }
static unsigned ru(BR *b, int n) { unsigned v = 0; while (n-- > 0) v = (v << 1) | rb(b); return v; }
static unsigned rue(BR *b) { int z = 0; while (!rb(b) && !b->err && z < 32) z++; return z ? ((1u << z) - 1 + ru(b, z)) : 0; }
static int rse(BR *b) { unsigned k = rue(b); return (k & 1) ? (int)((k + 1) / 2) : -(int)(k / 2); }
static void skip_scaling(BR *b, int n) { int last = 8, next = 8, j; for (j = 0; j < n; j++) { if (next) next = (last + rse(b) + 256) % 256; last = next ? next : last; } }

typedef struct { unsigned char *d; int nbits; int cap; } BW;
static void wb(BW *w, int v) { if (w->nbits < w->cap * 8) { if (v) w->d[w->nbits >> 3] |= (unsigned char)(0x80 >> (w->nbits & 7)); w->nbits++; } }
static void wu(BW *w, unsigned v, int n) { while (n-- > 0) wb(w, (v >> n) & 1); }

static unsigned be32(const unsigned char *p) { return ((unsigned)p[0] << 24) | (p[1] << 16) | (p[2] << 8) | p[3]; }
static void put32(unsigned char *p, unsigned v) { p[0] = (unsigned char)(v >> 24); p[1] = (unsigned char)(v >> 16); p[2] = (unsigned char)(v >> 8); p[3] = (unsigned char)v; }

/* SPS NAL (with emulation prevention) -> new SPS NAL. Returns new length, 0 = already as wanted, <0 error. */
static int patch_sps(const unsigned char *sps, int len, unsigned char *out, int outcap)
{
    unsigned char rbsp[512], nb[600];
    int n = 0, i, zeros = 0, payload, p_sig, p_after, o;
    BR b; BW w;
    unsigned profile, chroma = 1;
    if (len < 8 || len > 400 || (sps[0] & 0x1f) != 7) return -20;
    for (i = 1; i < len; i++) {                       /* strip emulation prevention bytes */
        if (zeros >= 2 && sps[i] == 3) { zeros = 0; continue; }
        rbsp[n++] = sps[i];
        zeros = sps[i] == 0 ? zeros + 1 : 0;
    }
    while (n > 0 && rbsp[n - 1] == 0) n--;            /* cabac_zero_words, if any */
    if (n < 4) return -21;
    payload = n * 8 - 1;                               /* position of the rbsp stop bit */
    while (payload >= 0 && !((rbsp[payload >> 3] >> (7 - (payload & 7))) & 1)) payload--;
    if (payload < 0) return -22;
    b.d = rbsp; b.nbits = payload; b.pos = 0; b.err = 0;
    profile = ru(&b, 8); ru(&b, 16); rue(&b);
    if (profile == 100 || profile == 110 || profile == 122 || profile == 244 || profile == 44 || profile == 83 || profile == 86 || profile == 118 || profile == 128) {
        chroma = rue(&b);
        if (chroma == 3) rb(&b);
        rue(&b); rue(&b); rb(&b);
        if (rb(&b)) { int cnt = chroma == 3 ? 12 : 8; for (i = 0; i < cnt; i++) if (rb(&b)) skip_scaling(&b, i < 6 ? 16 : 64); }
    }
    rue(&b);
    { unsigned poc = rue(&b);
      if (poc == 0) rue(&b);
      else if (poc == 1) { unsigned k, c; rb(&b); rse(&b); rse(&b); c = rue(&b); if (c > 255) return -23; for (k = 0; k < c; k++) rse(&b); } }
    rue(&b); rb(&b); rue(&b); rue(&b);
    if (!rb(&b)) rb(&b);
    rb(&b);
    if (rb(&b)) { rue(&b); rue(&b); rue(&b); rue(&b); }
    if (b.err) return -24;
    if (!rb(&b)) return -25;                           /* no VUI: leave the file alone */
    if (rb(&b)) { if (ru(&b, 8) == 255) ru(&b, 32); }  /* aspect ratio */
    if (rb(&b)) rb(&b);                                /* overscan */
    p_sig = b.pos;
    if (rb(&b)) {
        unsigned fmt = ru(&b, 3), full = rb(&b), cd = rb(&b), cp = 0, tc = 0, mc = 0;
        if (cd) { cp = ru(&b, 8); tc = ru(&b, 8); mc = ru(&b, 8); }
        (void)fmt;
        if (!b.err && full && cd && cp == 1 && tc == 1 && mc == 6) return 0;
    }
    p_after = b.pos;
    if (b.err) return -26;
    memset(nb, 0, sizeof nb);
    w.d = nb; w.nbits = 0; w.cap = (int)sizeof nb;
    b.pos = 0;
    while (b.pos < p_sig) wb(&w, rb(&b));
    wb(&w, 1); wu(&w, 5, 3); wb(&w, 1); wb(&w, 1); wu(&w, 1, 8); wu(&w, 1, 8); wu(&w, 6, 8);
    b.pos = p_after;
    while (b.pos < payload) wb(&w, rb(&b));
    wb(&w, 1);                                         /* rbsp stop bit + alignment zeros */
    n = (w.nbits + 7) / 8;
    o = 0; zeros = 0;
    if (outcap < 1) return -27;
    out[o++] = sps[0];
    for (i = 0; i < n; i++) {                          /* put emulation prevention back */
        if (zeros >= 2 && nb[i] <= 3) { if (o >= outcap) return -27; out[o++] = 3; zeros = 0; }
        if (o >= outcap) return -27;
        out[o++] = nb[i];
        zeros = nb[i] == 0 ? zeros + 1 : 0;
    }
    return o;
}

/* find child box `type` inside [start,end) of buf; returns offset of the box header or -1 */
static long find_box(const unsigned char *buf, long start, long end, const char *type)
{
    long p = start;
    while (p + 8 <= end) {
        unsigned sz = be32(buf + p);
        if (sz < 8 || p + (long)sz > end) return -1;
        if (!memcmp(buf + p + 4, type, 4)) return p;
        p += sz;
    }
    return -1;
}

int dv_fix_range_flag(const char *path)
{
    FILE *f = fopen(path, "r+b");
    unsigned char hdr[16], *moov = 0, *nm = 0, nsps[640];
    long pos = 0, fsize, moovOff = -1, trak, tend;
    unsigned moovSz = 0;
    int rc = -1;
    if (!f) return -1;
    fseek(f, 0, SEEK_END); fsize = ftell(f);
    while (pos + 8 <= fsize) {                         /* top-level boxes; the camcorder's files stay below 2 GB */
        unsigned sz;
        fseek(f, pos, SEEK_SET);
        if (fread(hdr, 1, 8, f) != 8) { rc = -2; goto done; }
        sz = be32(hdr);
        if (sz < 8 || pos + (long)sz > fsize) { rc = -3; goto done; }      /* 64-bit / open-ended boxes: not ours */
        if (!memcmp(hdr + 4, "moov", 4)) { moovOff = pos; moovSz = sz; }
        pos += sz;
    }
    if (moovOff < 0) { rc = -4; goto done; }
    if (moovOff + (long)moovSz != fsize) { rc = -5; goto done; }           /* moov must be the last box */
    if (moovSz > 8u * 1024 * 1024) { rc = -6; goto done; }
    moov = (unsigned char *)malloc(moovSz); nm = (unsigned char *)malloc(moovSz + 64);
    if (!moov || !nm) { rc = -7; goto done; }
    fseek(f, moovOff, SEEK_SET);
    if (fread(moov, 1, moovSz, f) != moovSz) { rc = -8; goto done; }
    rc = -9;
    trak = 8; tend = moovSz;
    for (;;) {                                         /* every trak: moov/trak/mdia/minf/stbl/stsd/avc1/avcC */
        long t = find_box(moov, trak, tend, "trak"), b, e, path[7], avcC;
        const char *names[4] = { "mdia", "minf", "stbl", "stsd" };
        int k, ok = 1, spsLen, newLen, delta;
        unsigned avcSz;
        if (t < 0) break;
        trak = t + be32(moov + t);
        path[0] = 0; path[1] = t; b = t + 8; e = trak;
        for (k = 0; k < 4 && ok; k++) { long x = find_box(moov, b, e, names[k]); if (x < 0) ok = 0; else { path[2 + k] = x; b = x + 8; e = x + be32(moov + x); } }
        if (!ok) continue;
        b += 8;                                        /* stsd: version/flags + entry count */
        { long x = find_box(moov, b, e, "avc1"); if (x < 0) continue; path[6] = x; b = x + 8 + 78; e = x + be32(moov + x); }
        avcC = find_box(moov, b, e, "avcC");
        if (avcC < 0) continue;
        avcSz = be32(moov + avcC);
        if (avcSz < 8 + 8 || (moov[avcC + 8 + 5] & 0x1f) != 1) { rc = -10; break; }      /* exactly one SPS */
        spsLen = (moov[avcC + 8 + 6] << 8) | moov[avcC + 8 + 7];
        if (8 + 8 + spsLen > (int)avcSz) { rc = -11; break; }
        newLen = patch_sps(moov + avcC + 16, spsLen, nsps, (int)sizeof nsps);
        if (newLen == 0) { rc = 1; break; }
        if (newLen < 0) { rc = newLen; break; }
        delta = newLen - spsLen;
        {   /* new moov = head + new SPS + tail, then fix the SPS length and the size of every enclosing box */
            long spsOff = avcC + 16, tail = spsOff + spsLen;
            unsigned newSz = moovSz + delta;
            memcpy(nm, moov, spsOff);
            memcpy(nm + spsOff, nsps, newLen);
            memcpy(nm + spsOff + newLen, moov + tail, moovSz - tail);
            nm[avcC + 14] = (unsigned char)(newLen >> 8); nm[avcC + 15] = (unsigned char)newLen;
            put32(nm + avcC, avcSz + delta);
            for (k = 0; k < 7; k++) put32(nm + path[k], be32(moov + path[k]) + delta);
            fseek(f, moovOff, SEEK_SET);
            if (fwrite(nm, 1, newSz, f) != newSz) { rc = -12; break; }
            fflush(f);
            if (delta < 0 && ftruncate(fileno(f), moovOff + (long)newSz) != 0) { rc = -13; break; }
            rc = 0;
        }
        break;
    }
done:
    if (moov) free(moov);
    if (nm) free(nm);
    fclose(f);
    return rc;
}

#ifdef RANGEFIX_MAIN
int main(int argc, char **argv) { int i; for (i = 1; i < argc; i++) printf("%s -> %d\n", argv[i], dv_fix_range_flag(argv[i])); return 0; }
#endif
