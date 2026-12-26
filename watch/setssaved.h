/* setssaved.h: the Sets timer's saved sets (docs/band-storage.md, storage budget): up to SV_MAX named copies of the five values of its setup page.
 * One file of fixed size, SV_PATH, read and written only by the band app, whole each time. Pure part, no libc: host-tested in watch/tests/setssaved_test.c.
 * The caller computes the CRC-32 of the SV_BODY bytes that follow `crc`. */
#ifndef SETSSAVED_H
#define SETSSAVED_H
#include "setsdir.h"
#define SV_PATH SETS_DIR "/saved.dat"
#define SV_MAGIC 0x31565353u                    /* "SSV1" little endian */
#define SV_MAX 5                                /* the rows of one page without scrolling */
#define SV_NAME 104                             /* the Keyboard's longest text (reply_app.h REPLY_MAX_LEN) and a NUL */
typedef struct { char name[SV_NAME]; unsigned total, rest_s, work_s, side_rest_s, side_work_s; } SvSet;
typedef struct { unsigned magic, crc, count; SvSet set[SV_MAX]; } SvFile;
#define SV_BODY (sizeof(SvFile) - 8u)

static __attribute__((unused)) void sv_clear(SvFile *f) { unsigned i; for (i = 0; i < sizeof *f; i++) ((unsigned char *)f)[i] = 0; f->magic = SV_MAGIC; }
static __attribute__((unused)) int sv_ok(const SvFile *f, unsigned crc) {
    unsigned i;
    if (f->magic != SV_MAGIC || f->crc != crc || f->count > SV_MAX) return 0;
    for (i = 0; i < f->count; i++) if (!f->set[i].name[0] || f->set[i].name[SV_NAME - 1]) return 0;
    return 1;
}
static __attribute__((unused)) int sv_same(const char *a, const char *b) { while (*a && *a == *b) { a++; b++; } return *a == *b; }
/* "Set N": N counts on from the number of saved sets, past the names already taken */
static __attribute__((unused)) void sv_default_name(const SvFile *f, char *out) {
    unsigned n = f->count, i, taken;
    do {
        n++; out[0] = 'S'; out[1] = 'e'; out[2] = 't'; out[3] = ' ';
        if (n > 9u) { out[4] = (char)('0' + n / 10u); out[5] = (char)('0' + n % 10u); out[6] = 0; } else { out[4] = (char)('0' + n); out[5] = 0; }
        for (i = 0, taken = 0; i < f->count; i++) if (sv_same(f->set[i].name, out)) taken = 1;
    } while (taken);                            /* at most SV_MAX names are taken: n stays below 11 */
}
/* appends `v` under a default name (its own name is ignored); its index, or -1 when the list is full */
static __attribute__((unused)) int sv_add(SvFile *f, const SvSet *v) {
    SvSet *d; unsigned i;
    if (f->count >= SV_MAX) return -1;
    d = &f->set[f->count];
    for (i = 0; i < SV_NAME; i++) d->name[i] = 0;
    sv_default_name(f, d->name);
    d->total = v->total; d->rest_s = v->rest_s; d->work_s = v->work_s; d->side_rest_s = v->side_rest_s; d->side_work_s = v->side_work_s;
    return (int)f->count++;
}
static __attribute__((unused)) void sv_delete(SvFile *f, unsigned n) {
    unsigned i; unsigned char *p = (unsigned char *)&f->set[0];
    if (n >= f->count) return;
    for (i = n * (unsigned)sizeof(SvSet); i < (SV_MAX - 1) * sizeof(SvSet); i++) p[i] = p[i + sizeof(SvSet)];
    for (; i < SV_MAX * sizeof(SvSet); i++) p[i] = 0;
    f->count--;
}
/* 1 when renamed; an empty or too long name changes nothing. Control characters become spaces (the name is one line) */
static __attribute__((unused)) int sv_rename(SvFile *f, unsigned n, const char *t, unsigned len) {
    unsigned i;
    if (n >= f->count || !len || len >= SV_NAME) return 0;
    for (i = 0; i < SV_NAME; i++) f->set[n].name[i] = i >= len ? 0 : (unsigned char)t[i] < 32 ? ' ' : t[i];
    return 1;
}
#endif
