/*
 * rv_fmt.c -- R3xx RAVE: the formatter (QD Accel 1.0b2's QaVFmt, itself the Gamma Fix's GfVFmt, host-tested there
 * against snprintf; verbatim but for the names), and on the Mac the two libc routines the compiler may call (the
 * engine links with -nostdlib). %s %c %d %u %x %X, flag 0, width, l.
 */
#ifndef RV_HOST
#include <MacTypes.h>
#endif
#include "rv.h"

#ifndef RV_HOST
void *memset(void *d, int c, __SIZE_TYPE__ n)
{
    unsigned char *p = (unsigned char *)d;
    while (n--) *p++ = (unsigned char)c;
    return d;
}

void *memcpy(void *d, const void *s, __SIZE_TYPE__ n)
{
    unsigned char *p = (unsigned char *)d;
    const unsigned char *q = (const unsigned char *)s;
    while (n--) *p++ = *q++;
    return d;
}
#endif

int RvStrLen(const char *s)
{
    int n = 0;
    while (s[n]) n++;
    return n;
}

static int PutC(char *o, int cap, int n, char c)
{
    if (n < cap - 1) { o[n] = c; return n + 1; }
    return n;
}

int RvVFmt(char *o, int cap, const char *f, va_list ap)
{
    int n = 0;
    if (cap <= 0) return 0;
    while (*f) {
        char c = *f++, tmp[12];
        Boolean zero = false, lng = false;
        int width = 0, k = 0, pad;
        if (c != '%') { n = PutC(o, cap, n, c); continue; }
        if (*f == '0') { zero = true; f++; }
        while (*f >= '0' && *f <= '9') width = width * 10 + (*f++ - '0');
        if (*f == 'l') { lng = true; f++; }
        c = *f;
        if (c) f++;
        switch (c) {
        case 's': {
            const char *s = va_arg(ap, const char *);
            if (!s) s = "(null)";
            pad = width - RvStrLen(s);
            while (pad-- > 0) n = PutC(o, cap, n, ' ');
            while (*s) n = PutC(o, cap, n, *s++);
            break;
        }
        case 'c':
            n = PutC(o, cap, n, (char)va_arg(ap, int));
            break;
        case 'd': case 'u': case 'X': case 'x': {
            unsigned long v;
            Boolean neg = false;
            unsigned base = (c == 'X' || c == 'x') ? 16 : 10;
            if (c == 'd') {
                long sv = lng ? va_arg(ap, long) : (long)va_arg(ap, int);
                if (sv < 0) { neg = true; v = (unsigned long)(-(sv + 1)) + 1; } else v = (unsigned long)sv;
            } else {
                v = lng ? va_arg(ap, unsigned long) : (unsigned long)va_arg(ap, unsigned int);
            }
            do {
                unsigned d = (unsigned)(v % base);
                tmp[k++] = (char)(d < 10 ? '0' + d : (c == 'X' ? 'A' : 'a') + d - 10);
                v /= base;
            } while (v && k < (int)sizeof(tmp));
            pad = width - k - (neg ? 1 : 0);
            if (!zero) while (pad-- > 0) n = PutC(o, cap, n, ' ');
            if (neg) n = PutC(o, cap, n, '-');
            if (zero) while (pad-- > 0) n = PutC(o, cap, n, '0');
            while (k) n = PutC(o, cap, n, tmp[--k]);
            break;
        }
        case '%':
            n = PutC(o, cap, n, '%');
            break;
        default:
            n = PutC(o, cap, n, '?');
            break;
        }
    }
    o[n] = 0;
    return n;
}

int RvFmt(char *o, int cap, const char *f, ...)
{
    va_list ap;
    int n;
    va_start(ap, f);
    n = RvVFmt(o, cap, f, ap);
    va_end(ap);
    return n;
}
