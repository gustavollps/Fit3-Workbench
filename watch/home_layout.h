#ifndef FIT3_HOME_LAYOUT_H
#define FIT3_HOME_LAYOUT_H
/* HCL2: 24 command/icon pairs, 24 little-endian 32-bit badges, then CRC32. */
#define HOME_LAYOUT_PATH "/user/home_layout.bin"
#define HOME_CELLS 24
#define HOME_ICON_COUNT 14
#define HOME_LAYOUT_SIZE 152
#define HOME_EMPTY 255u
static void home_default(unsigned char *v) {
    unsigned i; for (i=0; i<HOME_CELLS; ++i) { v[i*2]=i<8 ? i+1 : HOME_EMPTY; v[i*2+1]=i<8 ? i : HOME_EMPTY; }
}
static int home_valid(const unsigned char *v) {
    unsigned i, j;
    for (i=0; i<HOME_CELLS; ++i) {
        unsigned id=v[2*i], icon=v[2*i+1];
        if (id==HOME_EMPTY && icon==HOME_EMPTY) continue;
        if (id<1 || id>24 || icon>=HOME_ICON_COUNT || ((id==8)!=(icon==7))) return 0;
        for (j=0; j<i; ++j) if (v[2*j]==id) return 0;
    }
    return 1;
}
static void home_badges(const unsigned char *bytes, unsigned int *badges) {
    unsigned i;
    for (i=0; i<HOME_CELLS; ++i) {
        const unsigned char *p=bytes+52+4*i;
        badges[i]=(unsigned)p[0] | (unsigned)p[1]<<8 | (unsigned)p[2]<<16 | (unsigned)p[3]<<24;
    }
}

#endif
