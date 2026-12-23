/* tile_capability.c: respond to a virtual 061 read with a fresh nonce.
 * Included by tile_loader.c after hub.c. The caller patches the file export
 * handler's open call, not the generic filesystem open routine. */
#ifndef CAP_OPEN
#define CAP_OPEN(path, flags) ((int (*)(const char *, int))0x2c142cddu)((path), (flags))
#define CAP_WRITE(fd, data, n) f_write((fd), (data), (n))
#define CAP_CLOSE(fd) f_close(fd)
#endif
#define CAP_PREFIX "/user/tilecap/"
#define CAP_FILE "/user/tilecap.bin"
#define CAP_PREFIX_LEN 14
#define CAP_NONCE_LEN 32
#define CAP_REPLY_LEN 40

/* Do not create files named by the caller. Only the exact virtual path shape
 * selects the fixed response file. A failed or partial rewrite is an error:
 * never serve an older response. */
__attribute__((section(".text.entry.tile_cap_open")))
int tile_cap_open(const char *path, int flags) {
    const char prefix[] = CAP_PREFIX;
    char out[CAP_REPLY_LEN]; int i, fd, written;
#ifdef CALL_NAME
    { u32 kind = cn_path(path); if (kind) { cn_receive(kind, path + CN_PREFIX_LEN); return -1; } }   /* answered as a missing file; nothing is opened */
#endif
    for (i = 0; i < CAP_PREFIX_LEN; i++)
        if (path[i] != prefix[i]) return CAP_OPEN(path, flags);
    for (i = 0; i < CAP_NONCE_LEN; i++) {
        char c = path[CAP_PREFIX_LEN + i];
        if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'))) return CAP_OPEN(path, flags);
    }
    if (path[CAP_PREFIX_LEN + CAP_NONCE_LEN] != 0 || flags != 0) return CAP_OPEN(path, flags);
    out[0]='T'; out[1]='C'; out[2]='1'; out[3]=' ';
    for (i = 0; i < CAP_NONCE_LEN; i++) out[4+i] = path[CAP_PREFIX_LEN+i];
    out[36]=' '; out[37]=TILE_ORIGINAL_SUPPORTED ? '1' : '0';
    out[38]=TILE_ORIGINAL_SUPPORTED ? 'e' : '0'; out[39]='\n';
    fd = CAP_OPEN(CAP_FILE, 0x242); /* O_RDWR|O_CREAT|O_TRUNC */
    if (fd < 0) return -1;
    written = CAP_WRITE(fd, out, CAP_REPLY_LEN);
    CAP_CLOSE(fd);
    if (written != CAP_REPLY_LEN) return -1;
    return CAP_OPEN(CAP_FILE, flags);
}
