#include <assert.h>
#include <string.h>
#include <stdio.h>
static int opens, writes, closes, fail_open, short_write;
static char last_path[80], stored[40];
static int cap_open(const char *path, int flags) {
    opens++; strcpy(last_path, path);
    if (flags == 0x242 && fail_open) return -1;
    return flags == 0x242 ? 7 : 8;
}
static int cap_write(int fd, const void *buf, unsigned n) {
    assert(fd == 7 && n == sizeof(stored)); writes++;
    memcpy(stored, buf, n); return short_write ? (int)n - 1 : (int)n;
}
static int cap_close(int fd) { assert(fd == 7); closes++; return 0; }
#define CAP_OPEN(path, flags) cap_open(path, flags)
#define CAP_WRITE(fd, data, n) cap_write(fd, data, n)
#define CAP_CLOSE(fd) cap_close(fd)
#include "../tile_config.h"
#include "../tile_capability.c"
int main(void) {
    const char *path = "/user/tilecap/0123456789abcdef0123456789abcdef";
    assert(tile_cap_open(path, 0) == 8);
    assert(opens == 2 && writes == 1 && closes == 1);
    assert(!strcmp(last_path, "/user/tilecap.bin"));
    assert(TILE_ORIGINAL_SUPPORTED == 0); /* Must remain off until lifecycle verified. */
    assert(!memcmp(stored, "TC1 0123456789abcdef0123456789abcdef 00\n", 40));
    opens=writes=closes=0; fail_open=1;
    assert(tile_cap_open(path, 0) < 0 && opens == 1 && writes == 0);
    fail_open=0; short_write=1; opens=writes=closes=0;
    assert(tile_cap_open(path, 0) < 0 && opens == 1 && writes == 1 && closes == 1);
    short_write=0; opens=writes=closes=0;
    assert(tile_cap_open("/user/tilecap/0123456789abcdef0123456789abcdeF", 0) == 8);
    assert(opens == 1 && writes == 0);
    assert(tile_cap_open("/user/tilecap/a", 0) == 8 && writes == 0);
    assert(tile_cap_open("/user/tiles.cfg", 0) == 8 && writes == 0);
    assert(tile_cap_open(path, 1) == 8 && writes == 0);
    puts("tile capability hook host tests passed");
}
