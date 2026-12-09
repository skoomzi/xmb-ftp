/* PC check of mini.c's vsnprintf against the C library, for every format ftp_core and the plugin use */
#include <stdio.h>
#include <string.h>
#include <stdarg.h>
int mini_snprintf(char *out, size_t size, const char *fmt, ...);
static int fails;
#define CHECK(...) do { char a[300], b[300]; snprintf(a, sizeof a, __VA_ARGS__); mini_snprintf(b, sizeof b, __VA_ARGS__); \
    if (strcmp(a, b)) { printf("DIFF  libc [%s]\n      mini [%s]\n", a, b); fails++; } } while (0)
int main(void)
{
    CHECK("%crw-rw-rw- 1 psp psp %10u %s %2d %04d %s\r\n", 'd', 0u, "Dec", 7, 2026, "GAME");
    CHECK("%crw-rw-rw- 1 psp psp %10u %s %2d %04d %s\r\n", '-', 4294967295u, "Jan", 31, 11, "x.bin");
    CHECK("227 Entering Passive Mode (%d,%d,%d,%d,%d,%d)", 10, 42, 0, 22, 50001 >> 8, 50001 & 255);
    CHECK("229 Entering Extended Passive Mode (|||%d|)", 50999);
    CHECK("213 %u", 70594u); CHECK("257 \"%s\"", "/PSP/GAME"); CHECK("%s/%s", "/a", "b"); CHECK("ms0:%s", "/x");
    CHECK("%u.%u.%u.%u", 10u, 42u, 0u, 13u); CHECK("load %s: %08X", "COMMON", 0x80110802u); CHECK("%08X", 0u);
    CHECK("%d %d %d", -5, 0, -2147483647); CHECK("%x %X %5d|", 0xabcu, 0xABCu, 42); CHECK("100%% %c", 'z');
    CHECK("FTP ON:  FTP://%s/    L+R+SQUARE: OFF", "10.42.0.22"); CHECK("%s", "");
    { char t[8]; int n = mini_snprintf(t, sizeof t, "%s", "0123456789"); if (strcmp(t, "0123456") || n != 10) { printf("truncation wrong: [%s] %d\n", t, n); fails++; } }
    printf(fails ? "%d FAILED\n" : "mini vsnprintf OK\n", fails);
    return fails != 0;
}
