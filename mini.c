/*
 * mini.c - the few C library functions the XMB plugin needs. The plugin links without libc (-nostdlib):
 * newlib's start-up code and heap don't belong in a module loaded into the XMB, and memory there is tight.
 *
 * vsnprintf supports %s %d %u %x %X %c %%, a '0' flag and a field width (enough for ftp_core.c).
 */
#include <stdarg.h>
#include <stddef.h>

void *memset(void *d, int c, size_t n)
{
    unsigned char *p = d;
    while (n--) *p++ = (unsigned char)c;
    return d;
}

void *memcpy(void *d, const void *s, size_t n)
{
    unsigned char *p = d;
    const unsigned char *q = s;
    while (n--) *p++ = *q++;
    return d;
}

size_t strlen(const char *s)
{
    size_t n = 0;
    while (s[n]) n++;
    return n;
}

int memcmp(const void *a, const void *b, size_t n)
{
    const unsigned char *x = a, *y = b;
    for (; n; n--, x++, y++)
        if (*x != *y)
            return *x - *y;
    return 0;
}

int strcmp(const char *a, const char *b)
{
    while (*a && *a == *b) { a++; b++; }
    return (unsigned char)*a - (unsigned char)*b;
}

char *strcpy(char *d, const char *s)
{
    char *r = d;
    while ((*d++ = *s++)) {}
    return r;
}

int vsnprintf(char *out, size_t size, const char *fmt, va_list ap)
{
    size_t n = 0;
#define PUT(ch) do { if (n + 1 < size) out[n] = (ch); n++; } while (0)
    for (; *fmt; fmt++) {
        char tmp[12];
        const char *str;
        int len = 0, width = 0, zero = 0, i;
        if (*fmt != '%') { PUT(*fmt); continue; }
        fmt++;
        if (*fmt == '0') { zero = 1; fmt++; }
        while (*fmt >= '0' && *fmt <= '9') width = width * 10 + (*fmt++ - '0');
        switch (*fmt) {
        case 's':
            str = va_arg(ap, const char *);
            if (!str) str = "(null)";
            len = (int)strlen(str);
            break;
        case 'c':
            tmp[0] = (char)va_arg(ap, int);
            str = tmp; len = 1;
            break;
        case 'd': case 'u': case 'x': case 'X': {
            unsigned int v;
            int neg = 0, base = (*fmt == 'x' || *fmt == 'X') ? 16 : 10;
            const char *digits = (*fmt == 'x') ? "0123456789abcdef" : "0123456789ABCDEF";
            if (*fmt == 'd') {
                int sv = va_arg(ap, int);
                neg = sv < 0;
                v = neg ? (unsigned int)(-sv) : (unsigned int)sv;
            } else {
                v = va_arg(ap, unsigned int);
            }
            i = sizeof(tmp);
            do { tmp[--i] = digits[v % base]; v /= base; } while (v);
            if (neg) {
                if (zero) { PUT('-'); if (width) width--; }
                else tmp[--i] = '-';
            }
            str = tmp + i; len = (int)sizeof(tmp) - i;
            break;
        }
        case '%':
            str = "%"; len = 1;
            break;
        default:                        /* unknown: print it as is */
            PUT('%');
            if (!*fmt) goto done;
            PUT(*fmt);
            continue;
        }
        for (i = len; i < width; i++) PUT(zero ? '0' : ' ');
        for (i = 0; i < len; i++) PUT(str[i]);
    }
done:
    if (size) out[n < size ? n : size - 1] = '\0';
#undef PUT
    return (int)n;
}

int snprintf(char *out, size_t size, const char *fmt, ...)
{
    va_list ap;
    int n;
    va_start(ap, fmt);
    n = vsnprintf(out, size, fmt, ap);
    va_end(ap);
    return n;
}
