/* JPEG to an indexed zoom source. Decoder: TJpgDec R0.03 (license in third_party/tjpgd/tjpgd.c).
   Caller bounds the file and allocates the destination (PF_HEADER + width*height) and workspace.
   The compressed file stays immutable throughout decoding, preventing a changed slot from racing validation. */
#ifndef FIT3_PHOTOJPEG_H
#define FIT3_PHOTOJPEG_H
#include "photofile.h"
#include <stddef.h>
static void *pj_memset(void *dest, int c, size_t n) {
    unsigned char *p = (unsigned char *)dest; while (n--) *p++ = (unsigned char)c; return dest;
}
/* The freestanding f3x has no libc. Only memset is used with the chosen decoder configuration. */
#include "third_party/tjpgd/tjpgd.h"
#define memset pj_memset
#include "third_party/tjpgd/tjpgd.c"
#undef memset

#define PF_JPEG_WORK_BYTES 4096u

typedef struct {
    const pf_u8 *jpeg, *lut;
    pf_u32 length, pos, w, h;
    pf_u8 *idx;
} PjInput;
static size_t pj_read(JDEC *jd, uint8_t *dst, size_t len) {
    PjInput *in = (PjInput *)jd->device; size_t n = len, i;
    if (n > in->length - in->pos) n = in->length - in->pos;
    if (dst) for (i = 0; i < n; i++) dst[i] = in->jpeg[in->pos + i];
    in->pos += (pf_u32)n; return n;
}
static int pj_write(JDEC *jd, void *buf, JRECT *rect) {
    PjInput *in = (PjInput *)jd->device; const pf_u16 *pixels = (const pf_u16 *)buf; pf_u32 x, y;
    if (rect->right >= in->w || rect->bottom >= in->h || rect->left > rect->right || rect->top > rect->bottom) return 0;
    for (y = rect->top; y <= rect->bottom; y++) for (x = rect->left; x <= rect->right; x++) {
        pf_u32 rgb = *pixels++, lut = ((rgb >> 4) & 0xf00u) | ((rgb >> 3) & 0x0f0u) | ((rgb >> 1) & 0x00fu);
        in->idx[y * in->w + x] = in->lut[lut];
    }
    return 1;
}
/* out has PF_HEADER + w*h bytes; workspace must be suitably aligned for JDEC and PF_JPEG_WORK_BYTES bytes. */
static int pf_jpeg_decode_validated(const pf_u8 *b, pf_u32 n, pf_u8 *out, void *workspace, PfImage *im) {
    JDEC jd; PjInput in; pf_u32 i;
    if (pf_jpeg_size(b, n) != n) return 0;
    in.w = pf_u16le(b + 6); in.h = pf_u16le(b + 8);
    in.length = pf_u32le(b + 12); in.pos = 0;
    in.lut = b + PF_JPEG_HEADER + PF_JPEG_PALETTE;
    in.jpeg = b + PF_JPEG_PREFIX; in.idx = out + PF_HEADER;
    if (jd_prepare(&jd, pj_read, workspace, PF_JPEG_WORK_BYTES, &in) != JDR_OK || jd.width != in.w || jd.height != in.h) return 0;
    for (i = 0; i < PF_JPEG_PALETTE; i++) out[16u + i] = b[PF_JPEG_HEADER + i];
    if (jd_decomp(&jd, pj_write, 0) != JDR_OK) return 0;
    im->seq = b[4]; im->flags = b[5]; im->w = in.w; im->h = in.h; im->pal = out + 16; im->idx = in.idx;
    return 1;
}
#endif
