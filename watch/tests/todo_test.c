#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "../todo.h"
/* Golden bytes, produced by an independent Python implementation of docs/todo-sync.md. */
static const char *GOLDEN_DAT="54444f3104030201020004000000000007436f6d707261730300054c65697465010d50c3a36f20696e74656772616c0005436166c3a904576f726b01000b53656e64207265706f72748cb386a5";
static const char *GOLDEN_SAV="54444d31040302010400000001032556b71a";
static unsigned unhex(const char *h, td_u8 *out) { unsigned n=0; for (; h[0]; h+=2) { unsigned v; sscanf(h, "%2x", &v); out[n++]=(td_u8)v; } return n; }
/* Re-seals a modified file with a fresh CRC so only the field under test is wrong. */
static unsigned seal(td_u8 *f, unsigned len) { td_wr32(f+len-4, td_crc32(f, len-4)); return len; }
static int parses(const td_u8 *f, unsigned len) { TodoDoc d; return td_parse(&d, f, len); }
int main(void) {
    td_u8 dat[TD_MAX_FILE], bad[TD_MAX_FILE], sav[TD_MARKS_MAX], tmp[TD_MARKS_MAX]; TodoDoc d; TodoState s, s2; unsigned len, n, i; int snap;
    const td_u8 *p;
    assert(td_crc32((const td_u8 *)"123456789", 9)==0xCBF43926u);   /* the IEEE check value */
    len=unhex(GOLDEN_DAT, dat);
    assert(td_parse(&d, dat, len) && d.snapshot==0x01020304u && d.nlists==2 && d.nitems==4);
    p=td_list_name(&d, 0, &n); assert(n==7 && !memcmp(p, "Compras", 7)); assert(td_list_count(&d, 0)==3 && td_list_count(&d, 1)==1);
    p=td_list_name(&d, 1, &n); assert(n==4 && !memcmp(p, "Work", 4));
    p=td_item_text(&d, 1, &n, &snap); assert(snap==1 && n==13 && !memcmp(p, "P\xc3\xa3o integral", 13));   /* "Pão integral" */
    p=td_item_text(&d, 0, &n, &snap); assert(snap==0 && n==5 && !memcmp(p, "Leite", 5));
    p=td_item_text(&d, 3, &n, &snap); assert(snap==0 && n==11 && !memcmp(p, "Send report", 11));
    /* State starts equal to the snapshot. */
    td_state_init(&d, &s); assert(td_changed_count(&d, &s)==0 && td_list_open(&d, &s, 0)==2 && td_list_open(&d, &s, 1)==1);
    assert(td_toggle(&d, &s, 0)==1 && td_toggle(&d, &s, 1)==0 && td_toggle(&d, &s, 4)==-1);
    assert(td_changed_count(&d, &s)==2 && td_list_open(&d, &s, 0)==2);
    n=td_marks_encode(&d, &s, sav, sizeof sav);
    { td_u8 want[TD_MARKS_MAX]; unsigned w=unhex(GOLDEN_SAV, want); assert(n==w && !memcmp(sav, want, w)); }
    assert(td_marks_encode(&d, &s, tmp, n-1)==0);
    assert(td_toggle(&d, &s, 0)==0 && td_changed_count(&d, &s)==1);   /* back to the snapshot: no longer a change */
    assert(td_toggle(&d, &s, 0)==1);
    /* Reload the marks as the band does after a restart. */
    td_state_init(&d, &s2); assert(td_marks_load(&d, &s2, sav, n) && !memcmp(&s, &s2, sizeof s) && td_changed_count(&d, &s2)==2);
    /* Marks for another snapshot, a damaged file or an inconsistent one are ignored and leave the state alone. */
    td_state_init(&d, &s2);
    memcpy(tmp, sav, n); tmp[4]^=1; seal(tmp, n); assert(!td_marks_load(&d, &s2, tmp, n));        /* other snapshot */
    memcpy(tmp, sav, n); tmp[12]^=1; assert(!td_marks_load(&d, &s2, tmp, n));                       /* CRC */
    memcpy(tmp, sav, n); tmp[12]^=0x10; seal(tmp, n); assert(!td_marks_load(&d, &s2, tmp, n));      /* bit past nitems */
    memcpy(tmp, sav, n); tmp[13]^=0x01; seal(tmp, n); assert(!td_marks_load(&d, &s2, tmp, n));      /* changed bit without a difference */
    assert(!td_marks_load(&d, &s2, sav, n-1) && !td_marks_load(&d, &s2, sav, n+1) && !td_marks_load(&d, &s2, 0, 0));
    assert(td_changed_count(&d, &s2)==0);
    /* Rejected files: every truncation, every flipped byte (CRC), and resealed field errors. */
    for (i=0; i<len; ++i) assert(!parses(dat, i));
    for (i=0; i<len; ++i) { memcpy(bad, dat, len); bad[i]^=0x40; assert(!parses(bad, len)); }
    memcpy(bad, dat, len); bad[0]='X'; seal(bad, len); assert(!parses(bad, len));                    /* magic */
    memcpy(bad, dat, len); bad[9]=1; seal(bad, len); assert(!parses(bad, len));                      /* reserved */
    memcpy(bad, dat, len); bad[8]=9; seal(bad, len); assert(!parses(bad, len));                      /* too many lists */
    memcpy(bad, dat, len); bad[10]=5; seal(bad, len); assert(!parses(bad, len));                     /* item count disagrees */
    memcpy(bad, dat, len); bad[10]=(td_u8)(TD_MAX_ITEMS+1u); bad[11]=(td_u8)((TD_MAX_ITEMS+1u)>>8); seal(bad, len); assert(!parses(bad, len));   /* over the item cap */
    memcpy(bad, dat, len); bad[16]=0; seal(bad, len); assert(!parses(bad, len));                     /* empty list name */
    memcpy(bad, dat, len); bad[16]=25; seal(bad, len); assert(!parses(bad, len));                    /* name too long */
    memcpy(bad, dat, len); bad[24]=25; seal(bad, len); assert(!parses(bad, len));                    /* list claims more items than the file holds */
    memcpy(bad, dat, len); bad[25]=2; seal(bad, len); assert(!parses(bad, len));                     /* unknown item flag */
    memcpy(bad, dat, len); bad[26]=0; seal(bad, len); assert(!parses(bad, len));                     /* empty item */
    memcpy(bad, dat, len); bad[26]=(td_u8)(TD_TEXT_MAX+1u); seal(bad, len); assert(!parses(bad, len));  /* item too long */
    memcpy(bad, dat, len); bad[27]='\n'; seal(bad, len); assert(!parses(bad, len));                  /* control character */
    memcpy(bad, dat, len); memmove(bad+len-3, bad+len-4, 4); len++; bad[len-5]=0; seal(bad, len); assert(!parses(bad, len)); len--;   /* trailing byte after the last item */
    /* UTF-8 validation. */
    { const td_u8 ok[]={0xC3,0xA9}, ovl[]={0xC0,0x80}, sur[]={0xED,0xA0,0x80}, hi[]={0xF4,0x90,0x80,0x80}, cut[]={0xE2,0x82}, c1[]={0xC2,0x85}, emo[]={0xF0,0x9F,0x98,0x80};
      assert(td_text_ok(ok, 2) && td_text_ok(emo, 4) && td_text_ok((const td_u8 *)"abc", 3));
      assert(!td_text_ok(ovl, 2) && !td_text_ok(sur, 3) && !td_text_ok(hi, 4) && !td_text_ok(cut, 2) && !td_text_ok(c1, 2) && !td_text_ok((const td_u8 *)"a\x7f", 2)); }
    /* A full-length item (TD_TEXT_MAX bytes) parses; the companion keeps the whole file under TD_MAX_FILE. */
    { td_u8 f[TD_HEADER+1+1+1+2+TD_TEXT_MAX+4]; unsigned at=TD_HEADER; memset(f, 0, sizeof f); memcpy(f, "TDO1", 4); f[8]=1; f[10]=1;
      f[at++]=1; f[at++]='L'; f[at++]=1; f[at++]=0; f[at++]=(td_u8)TD_TEXT_MAX; memset(f+at, 'y', TD_TEXT_MAX); at+=TD_TEXT_MAX; at+=4;
      assert(at==sizeof f); seal(f, at); assert(td_parse(&d, f, at)); p=td_item_text(&d, 0, &n, &snap); assert(n==TD_TEXT_MAX && p[0]=='y'); }
    /* Row preview: whole when it fits, else cut on a character boundary, preferably at a space, no trailing space. */
    { const td_u8 *t=(const td_u8 *)"Ligar para o Joao amanha cedo sem falta, e depois o banco";   /* 57 bytes */
      const td_u8 *w=(const td_u8 *)"aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa";              /* 46, no space */
      td_u8 u[44]; unsigned k;
      assert(td_preview_len(t, 20, 40)==20 && td_preview_len(t, 40, 40)==40);
      assert(td_preview_len(t, 57, 40)==40 && t[39]==',' && t[40]==' ');                 /* "... sem falta," ends right before a space */
      assert(td_preview_len(t, 57, 36)==33);                                             /* mid-word at 36: back to "... cedo sem" */
      assert(td_preview_len(w, 46, 40)==40);                                             /* no space: hard cut */
      for (k=0; k<44; k+=2) { u[k]=0xC3; u[k+1]=0xA9; }                                  /* "é" x 22 */
      assert(td_preview_len(u, 44, 40)==40 && td_preview_len(u, 44, 39)==38);           /* never splits a character */
      assert(td_preview_len((const td_u8 *)"abcdefg   hij", 13, 10)==7); }                /* trailing spaces dropped */
    /* Maximum size: lists of 200, 200 and 200 items would be 600 = the item cap; every text 160 bytes gives a 97 KB file, past 16-bit offsets. */
    { static td_u8 big[TD_MAX_FILE+64]; unsigned at=TD_HEADER, l, k; td_u8 *f=big; const td_u8 *tp;
      f[0]='T'; f[1]='D'; f[2]='O'; f[3]='1'; f[4]=7; f[8]=3; f[10]=(td_u8)(600&255); f[11]=(td_u8)(600>>8);
      for (l=0; l<3; ++l) { f[at++]=TD_NAME_MAX; memset(f+at, 'a'+(int)l, TD_NAME_MAX); at+=TD_NAME_MAX; f[at++]=200;
          for (k=0; k<200; ++k) { f[at++]=(td_u8)(k&1); f[at++]=TD_TEXT_MAX; memset(f+at, 'a'+(int)l, TD_TEXT_MAX); f[at+TD_TEXT_MAX-1]=(td_u8)('0'+(int)(k%10)); at+=TD_TEXT_MAX; } }
      at+=4; assert(at<=TD_MAX_FILE && at>65535u); seal(f, at); assert(td_parse(&d, f, at) && d.nitems==600 && d.list_first[3]==600 && td_list_count(&d, 0)==200);
      tp=td_item_text(&d, 599, &n, &snap); assert(n==TD_TEXT_MAX && tp[0]=='c' && tp[TD_TEXT_MAX-1]=='9' && snap==1 && d.item_off[599]>65535u);
      td_state_init(&d, &s); assert(td_toggle(&d, &s, 599)>=0 && td_marks_encode(&d, &s, sav, sizeof sav)==TD_MARKS_MAX && td_marks_load(&d, &s2, sav, TD_MARKS_MAX));
      assert(td_bit(s2.changed, 599) && td_changed_count(&d, &s2)==1);
      /* one item over the per-list cap, and one over the global cap, are rejected */
      f[TD_HEADER+1+TD_NAME_MAX]=201; seal(f, at); assert(!td_parse(&d, f, at));
      f[TD_HEADER+1+TD_NAME_MAX]=200; f[10]=(td_u8)(601&255); f[11]=(td_u8)(601>>8); seal(f, at); assert(!td_parse(&d, f, at)); }
    /* An empty snapshot is valid. */
    { td_u8 e[TD_HEADER+4]; memset(e, 0, sizeof e); memcpy(e, "TDO1", 4); seal(e, sizeof e);
      assert(td_parse(&d, e, sizeof e) && d.nitems==0 && d.nlists==0 && td_marks_encode(&d, &s, sav, sizeof sav)==16); }
    /* Independently generated TDO2 fixture, including source totals larger than the snapshot. */
    { unsigned z=unhex("54444f3204030201010002000000000004576f726b021e000400000141010142b03b747e", bad);
      assert(td_parse(&d,bad,z)); td_state_init(&d,&s);
      assert(td_list_total(&d,0)==34 && td_list_done(&d,&s,0)==4 && td_list_open(&d,&s,0)==30);
      assert(td_toggle(&d,&s,0)==1 && td_list_done(&d,&s,0)==5);
      assert(td_toggle(&d,&s,1)==0 && td_list_done(&d,&s,0)==4);
      bad[22]=0; bad[23]=0; seal(bad,z); assert(!td_parse(&d,bad,z));
      bad[22]=bad[23]=bad[24]=bad[25]=255; seal(bad,z);
      assert(td_parse(&d,bad,z)); td_state_init(&d,&s); assert(td_list_total(&d,0)==131070u && td_list_done(&d,&s,0)==65535u);
      assert(td_toggle(&d,&s,0)==1 && td_list_done(&d,&s,0)==65536u);
    }
    puts("todo_test ok"); return 0;
}
