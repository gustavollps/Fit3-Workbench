#ifndef FIT3_HOME_LAYOUT_H
#define FIT3_HOME_LAYOUT_H
/* HCL3: command/icon pairs, badges, paired device commands and labels, then CRC32. */
#define HOME_LAYOUT_PATH "/user/home_layout.bin"
#define HOME_CELLS 24
#define HOME_ICON_COUNT 15
#define HOME_GENERIC_ICON 14
#define HOME_TEXT_SIZE 24
#define HOME_EXTRA_SIZE 73
#define HOME_EXTRA_OFFSET 148
#define HOME_LAYOUT_V2_SIZE 152
#define HOME_LAYOUT_V1_SIZE 56
#define HOME_LAYOUT_SIZE 1904
#define HOME_EMPTY 255u
static void home_default(unsigned char *v) {
    unsigned i; for (i=0; i<HOME_CELLS; ++i) { v[i*2]=i<8 ? i+1 : HOME_EMPTY; v[i*2+1]=i<8 ? i : HOME_EMPTY; }
}
static int home_valid(const unsigned char *v) {
    unsigned i, j;
    for (i=0; i<HOME_CELLS; ++i) {
        unsigned id=v[2*i], icon=v[2*i+1];
        if (id==HOME_EMPTY && icon==HOME_EMPTY) continue;
        if (id<1 || id>24 || icon>=HOME_ICON_COUNT || (id==8 && icon!=7)) return 0;
        for (j=0; j<i; ++j) if (v[2*j]==id) return 0;
    }
    return 1;
}
static int home_legacy_valid(const unsigned char *v) {
    unsigned i; if (!home_valid(v)) return 0;
    for (i=0;i<HOME_CELLS;i++) if (v[2*i+1]==HOME_GENERIC_ICON) return 0;
    return 1;
}
/* HCL3 stores the off command and three bounded ASCII labels per generic tile. */
static int home_extra_valid(const unsigned char *b) {
    unsigned i, j, k, id, other; volatile unsigned char seen[25];
    for (i=0;i<25;i++) seen[i]=0;
    if (!home_valid(b+4)) return 0;
    for (i=0;i<HOME_CELLS;i++) {
        id=b[4+2*i]; if (id!=HOME_EMPTY) seen[id]=1;
    }
    for (i=0;i<HOME_CELLS;i++) {
        const unsigned char *p=b+HOME_EXTRA_OFFSET+i*HOME_EXTRA_SIZE;
        id=b[4+2*i]; other=p[0];
        if (b[5+2*i]!=HOME_GENERIC_ICON) {
            if (other) return 0;
            for (j=HOME_TEXT_SIZE+1;j<HOME_EXTRA_SIZE;j++) if (p[j]) return 0;
        } else {
            if (id==HOME_EMPTY || other<1 || other>24 || seen[other]) return 0;
            seen[other]=1;
        }
        for (j=0;j<3;j++) {
            const unsigned char *text=p+1+j*HOME_TEXT_SIZE;
            if (b[5+2*i]==HOME_GENERIC_ICON && !text[0]) return 0;
            for (k=0;k<HOME_TEXT_SIZE && text[k];k++) if (text[k]<32 || text[k]>126) return 0;
            if (k==HOME_TEXT_SIZE || (id==HOME_EMPTY && text[0])) return 0;
        }
    }
    return 1;
}
/* Legacy layouts have no stored scene numbers, so retain their former visible ordering. */
static void home_legacy_badges(const unsigned char *v, unsigned int *badges) {
    unsigned i, j, count, ordinal;
    for (i=0; i<HOME_CELLS; ++i) {
        count=ordinal=0;
        if (v[2*i] != HOME_EMPTY) for (j=0; j<HOME_CELLS; ++j)
            if (v[2*j+1] == v[2*i+1]) { ++count; if (j<=i) ++ordinal; }
        badges[i] = count>1 ? ordinal : 0;
    }
}
static void home_badges(const unsigned char *bytes, unsigned int *badges) {
    unsigned i;
    for (i=0; i<HOME_CELLS; ++i) {
        const unsigned char *p=bytes+52+4*i;
        badges[i]=(unsigned)p[0] | (unsigned)p[1]<<8 | (unsigned)p[2]<<16 | (unsigned)p[3]<<24;
    }
}

#endif
