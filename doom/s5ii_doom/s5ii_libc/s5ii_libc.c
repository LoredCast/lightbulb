/*
 * Minimal freestanding C runtime for bare-metal AArch64 Doom on Lumix S5 II.
 * Zero floating-point / NEON instructions (-mgeneral-regs-only safe).
 */

#include <stdint.h>
#include <stddef.h>
#include <stdarg.h>
#include <stdbool.h>
#include <ctype.h>
#include <errno.h>
#include <string.h>
#include <stdlib.h>
#include <stdio.h>
#include <sys/stat.h>
#include <unistd.h>
#include "../s5ii_runtime.h"

int errno = 0;

/* ---------- Runtime state ---------- */
uint8_t *g_s5ii_wad_base = NULL;
size_t   g_s5ii_wad_size = 0;

static uint8_t *g_heap_start = NULL;
static uint8_t *g_heap_cur   = NULL;
static uint8_t *g_heap_end   = NULL;
static uint32_t g_heap_peak  = 0;

static volatile uint8_t *g_log_buf = NULL;
static size_t            g_log_cap = 0;
static uint32_t          g_log_pos = 0;

static s5ii_jmp_buf *g_exit_jmp  = NULL;
static int           g_exit_code = 0;
static unsigned int  g_rand_seed = 1;

typedef struct heap_blk {
    size_t size;              /* payload size (16-byte aligned) */
    uint32_t is_free;
    uint32_t magic;           /* 0x55AA1234 */
    struct heap_blk *next;    /* free list next */
    uint64_t _pad;            /* keep header 32 bytes (16B aligned) */
} heap_blk_t;

#define HEAP_MAGIC 0x55AA1234U
static heap_blk_t *g_free_list = NULL;

void s5ii_libc_init(uintptr_t heap_base, size_t heap_size,
                    uintptr_t log_base, size_t log_size)
{
    g_heap_start = (uint8_t *)heap_base;
    g_heap_cur   = g_heap_start;
    g_heap_end   = g_heap_start + heap_size;
    g_heap_peak  = 0;
    g_free_list  = NULL;

    g_log_buf = (volatile uint8_t *)log_base;
    g_log_cap = log_size;
    g_log_pos = 0;
    if (g_log_buf && g_log_cap > 0)
        g_log_buf[0] = 0;

    g_exit_jmp  = NULL;
    g_exit_code = 0;
}

uint32_t s5ii_heap_peak_used(void) { return g_heap_peak; }
uint32_t s5ii_log_length(void)     { return g_log_pos; }
void s5ii_set_exit_jmp(s5ii_jmp_buf *env) { g_exit_jmp = env; }
int  s5ii_last_exit_code(void)     { return g_exit_code; }

static void log_putc(char c)
{
    if (!g_log_buf || g_log_cap < 2)
        return;
    if (g_log_pos + 1 < g_log_cap) {
        g_log_buf[g_log_pos++] = (uint8_t)c;
        g_log_buf[g_log_pos]   = 0;
    }
}

/* ---------- Memory & string functions ---------- */
void *memcpy(void *dst, const void *src, size_t n)
{
    uint8_t *d = (uint8_t *)dst;
    const uint8_t *s = (const uint8_t *)src;
    if ((((uintptr_t)d | (uintptr_t)s) & 7) == 0) {
        while (n >= 8) {
            *(uint64_t *)d = *(const uint64_t *)s;
            d += 8; s += 8; n -= 8;
        }
    }
    while (n--) *d++ = *s++;
    return dst;
}

void *memmove(void *dst, const void *src, size_t n)
{
    uint8_t *d = (uint8_t *)dst;
    const uint8_t *s = (const uint8_t *)src;
    if (d == s || n == 0) return dst;
    if (d < s) {
        while (n--) *d++ = *s++;
    } else {
        d += n; s += n;
        while (n--) *--d = *--s;
    }
    return dst;
}

void *memset(void *dst, int c, size_t n)
{
    uint8_t *d = (uint8_t *)dst;
    uint8_t b = (uint8_t)c;
    if (((uintptr_t)d & 7) == 0 && n >= 8) {
        uint64_t w = (uint64_t)b;
        w |= w << 8; w |= w << 16; w |= w << 32;
        while (n >= 8) {
            *(uint64_t *)d = w;
            d += 8; n -= 8;
        }
    }
    while (n--) *d++ = b;
    return dst;
}

int memcmp(const void *a, const void *b, size_t n)
{
    const uint8_t *p = (const uint8_t *)a;
    const uint8_t *q = (const uint8_t *)b;
    while (n--) {
        if (*p != *q) return (int)*p - (int)*q;
        p++; q++;
    }
    return 0;
}

void *memchr(const void *s, int c, size_t n)
{
    const uint8_t *p = (const uint8_t *)s;
    uint8_t target = (uint8_t)c;
    while (n--) {
        if (*p == target) return (void *)p;
        p++;
    }
    return NULL;
}

size_t strlen(const char *s)
{
    const char *p = s;
    while (*p) p++;
    return (size_t)(p - s);
}

size_t strnlen(const char *s, size_t max)
{
    size_t n = 0;
    while (n < max && s[n]) n++;
    return n;
}

char *strcpy(char *dst, const char *src)
{
    char *d = dst;
    while ((*d++ = *src++) != '\0') {}
    return dst;
}

char *strncpy(char *dst, const char *src, size_t n)
{
    size_t i = 0;
    for (; i < n && src[i]; i++) dst[i] = src[i];
    for (; i < n; i++) dst[i] = '\0';
    return dst;
}

char *strcat(char *dst, const char *src)
{
    char *d = dst + strlen(dst);
    while ((*d++ = *src++) != '\0') {}
    return dst;
}

char *strncat(char *dst, const char *src, size_t n)
{
    char *d = dst + strlen(dst);
    while (n-- && *src) *d++ = *src++;
    *d = '\0';
    return dst;
}

int strcmp(const char *a, const char *b)
{
    while (*a && (*a == *b)) { a++; b++; }
    return (int)(unsigned char)*a - (int)(unsigned char)*b;
}

int strncmp(const char *a, const char *b, size_t n)
{
    while (n--) {
        if (*a != *b || *a == '\0')
            return (int)(unsigned char)*a - (int)(unsigned char)*b;
        a++; b++;
    }
    return 0;
}

int strcasecmp(const char *a, const char *b)
{
    while (*a && tolower((unsigned char)*a) == tolower((unsigned char)*b)) {
        a++; b++;
    }
    return tolower((unsigned char)*a) - tolower((unsigned char)*b);
}

int strncasecmp(const char *a, const char *b, size_t n)
{
    while (n--) {
        int ca = tolower((unsigned char)*a);
        int cb = tolower((unsigned char)*b);
        if (ca != cb || ca == 0) return ca - cb;
        a++; b++;
    }
    return 0;
}

char *strchr(const char *s, int c)
{
    char ch = (char)c;
    while (*s) {
        if (*s == ch) return (char *)s;
        s++;
    }
    return ch == '\0' ? (char *)s : NULL;
}

char *strrchr(const char *s, int c)
{
    char ch = (char)c;
    const char *last = NULL;
    while (*s) {
        if (*s == ch) last = s;
        s++;
    }
    return ch == '\0' ? (char *)s : (char *)last;
}

char *strstr(const char *haystack, const char *needle)
{
    size_t nlen = strlen(needle);
    if (nlen == 0) return (char *)haystack;
    for (; *haystack; haystack++) {
        if (*haystack == *needle && strncmp(haystack, needle, nlen) == 0)
            return (char *)haystack;
    }
    return NULL;
}

char *strdup(const char *s)
{
    size_t n = strlen(s) + 1;
    char *p = (char *)malloc(n);
    if (p) memcpy(p, s, n);
    return p;
}

char *strerror(int errnum)
{
    (void)errnum;
    return "s5ii-error";
}

/* ---------- Heap allocator (16-byte aligned) ---------- */
void *malloc(size_t size)
{
    if (size == 0) size = 16;
    size = (size + 15UL) & ~15UL;

    /* First-fit search in free list */
    heap_blk_t **pp = &g_free_list;
    while (*pp) {
        heap_blk_t *b = *pp;
        if (b->size >= size) {
            *pp = b->next;
            b->is_free = 0;
            b->next = NULL;
            return (void *)(b + 1);
        }
        pp = &b->next;
    }

    size_t need = sizeof(heap_blk_t) + size;
    if (!g_heap_cur || (size_t)(g_heap_end - g_heap_cur) < need) {
        errno = ENOMEM;
        return NULL;
    }

    heap_blk_t *blk = (heap_blk_t *)g_heap_cur;
    g_heap_cur += need;
    uint32_t used = (uint32_t)(g_heap_cur - g_heap_start);
    if (used > g_heap_peak) g_heap_peak = used;

    blk->size = size;
    blk->is_free = 0;
    blk->magic = HEAP_MAGIC;
    blk->next = NULL;
    return (void *)(blk + 1);
}

void *calloc(size_t nmemb, size_t size)
{
    size_t total = nmemb * size;
    void *p = malloc(total);
    if (p) memset(p, 0, total);
    return p;
}

void free(void *ptr)
{
    if (!ptr) return;
    heap_blk_t *blk = ((heap_blk_t *)ptr) - 1;
    if (blk->magic != HEAP_MAGIC || blk->is_free)
        return;
    blk->is_free = 1;
    blk->next = g_free_list;
    g_free_list = blk;
}

void *realloc(void *ptr, size_t size)
{
    if (!ptr) return malloc(size);
    if (size == 0) { free(ptr); return NULL; }
    heap_blk_t *blk = ((heap_blk_t *)ptr) - 1;
    if (blk->magic == HEAP_MAGIC && blk->size >= size)
        return ptr;
    void *np = malloc(size);
    if (!np) return NULL;
    size_t copy_sz = (blk->magic == HEAP_MAGIC && blk->size < size) ? blk->size : size;
    memcpy(np, ptr, copy_sz);
    free(ptr);
    return np;
}

/* ---------- Numeric / stdlib ---------- */
int abs(int x)   { return x < 0 ? -x : x; }
long labs(long x) { return x < 0 ? -x : x; }

int rand(void)
{
    g_rand_seed = g_rand_seed * 1103515245U + 12345U;
    return (int)((g_rand_seed >> 16) & 0x7fff);
}

void srand(unsigned int seed) { g_rand_seed = seed; }

unsigned long strtoul(const char *nptr, char **endptr, int base)
{
    const char *s = nptr;
    while (isspace((unsigned char)*s)) s++;
    bool neg = false;
    if (*s == '-') { neg = true; s++; }
    else if (*s == '+') { s++; }

    if (base == 0) {
        if (s[0] == '0' && (s[1] == 'x' || s[1] == 'X')) { base = 16; s += 2; }
        else if (s[0] == '0') { base = 8; s++; }
        else { base = 10; }
    } else if (base == 16 && s[0] == '0' && (s[1] == 'x' || s[1] == 'X')) {
        s += 2;
    }

    unsigned long val = 0;
    const char *start = s;
    while (*s) {
        int d;
        if (*s >= '0' && *s <= '9') d = *s - '0';
        else if (*s >= 'a' && *s <= 'z') d = *s - 'a' + 10;
        else if (*s >= 'A' && *s <= 'Z') d = *s - 'A' + 10;
        else break;
        if (d >= base) break;
        val = val * (unsigned long)base + (unsigned long)d;
        s++;
    }
    if (endptr) *endptr = (char *)(s == start ? nptr : s);
    return neg ? (unsigned long)(-(long)val) : val;
}

long strtol(const char *nptr, char **endptr, int base)
{
    return (long)strtoul(nptr, endptr, base);
}

int atoi(const char *s)  { return (int)strtol(s, NULL, 10); }
long atol(const char *s) { return strtol(s, NULL, 10); }

static void swap_bytes(uint8_t *a, uint8_t *b, size_t sz)
{
    while (sz--) {
        uint8_t t = *a; *a++ = *b; *b++ = t;
    }
}

void qsort(void *base, size_t nmemb, size_t size,
           int (*compar)(const void *, const void *))
{
    if (nmemb < 2 || size == 0) return;
    uint8_t *arr = (uint8_t *)base;
    /* Shellsort: O(n log^2 n), zero recursion / zero extra stack */
    for (size_t gap = nmemb / 2; gap > 0; gap /= 2) {
        for (size_t i = gap; i < nmemb; i++) {
            for (size_t j = i; j >= gap; j -= gap) {
                uint8_t *a = arr + (j - gap) * size;
                uint8_t *b = arr + j * size;
                if (compar(a, b) > 0) swap_bytes(a, b, size);
                else break;
            }
        }
    }
}

char *getenv(const char *name) { (void)name; return NULL; }
int atexit(void (*func)(void)) { (void)func; return 0; }
int system(const char *cmd)    { (void)cmd; return -1; }

void exit(int status)
{
    g_exit_code = status;
    if (g_exit_jmp)
        s5ii_longjmp(*g_exit_jmp, 1);
    while (1) {}
}

void abort(void) { exit(-99); }

/* ---------- Minimal printf / vsnprintf / sscanf ---------- */
typedef struct {
    char  *buf;
    size_t cap;
    size_t len;
    bool   to_log;
} fmt_out_t;

static void fout_ch(fmt_out_t *o, char c)
{
    if (o->to_log) {
        log_putc(c);
        o->len++;
        return;
    }
    if (o->buf && o->cap > 0 && o->len + 1 < o->cap)
        o->buf[o->len] = c;
    o->len++;
}

static void fout_pad(fmt_out_t *o, char pad, int count)
{
    while (count-- > 0) fout_ch(o, pad);
}

static void fout_str(fmt_out_t *o, const char *s, int width, int prec, bool left)
{
    if (!s) s = "(null)";
    int slen = (int)strlen(s);
    if (prec >= 0 && prec < slen) slen = prec;
    if (!left && width > slen) fout_pad(o, ' ', width - slen);
    for (int i = 0; i < slen; i++) fout_ch(o, s[i]);
    if (left && width > slen) fout_pad(o, ' ', width - slen);
}

static void fout_uint(fmt_out_t *o, uint64_t val, int base, bool upper,
                      bool neg, int width, int prec, bool zero, bool left)
{
    const char *digits = upper ? "0123456789ABCDEF" : "0123456789abcdef";
    char tmp[32];
    int n = 0;
    if (val == 0 && prec != 0) {
        tmp[n++] = '0';
    } else {
        while (val > 0) {
            tmp[n++] = digits[val % (uint64_t)base];
            val /= (uint64_t)base;
        }
    }
    int zpad = (prec > n) ? (prec - n) : 0;
    int total = n + zpad + (neg ? 1 : 0);
    if (!left && !zero && width > total) fout_pad(o, ' ', width - total);
    if (neg) fout_ch(o, '-');
    if (!left && zero && prec < 0 && width > total) fout_pad(o, '0', width - total);
    fout_pad(o, '0', zpad);
    while (n > 0) fout_ch(o, tmp[--n]);
    if (left && width > total) fout_pad(o, ' ', width - total);
}

static int do_vformat(fmt_out_t *o, const char *fmt, va_list ap)
{
    while (*fmt) {
        if (*fmt != '%') {
            fout_ch(o, *fmt++);
            continue;
        }
        fmt++;
        bool left = false, zero = false;
        while (*fmt == '-' || *fmt == '0' || *fmt == '+' || *fmt == ' ' || *fmt == '#') {
            if (*fmt == '-') left = true;
            if (*fmt == '0') zero = true;
            fmt++;
        }
        int width = 0;
        if (*fmt == '*') { width = va_arg(ap, int); fmt++; }
        else { while (isdigit((unsigned char)*fmt)) width = width * 10 + (*fmt++ - '0'); }

        int prec = -1;
        if (*fmt == '.') {
            fmt++;
            prec = 0;
            if (*fmt == '*') { prec = va_arg(ap, int); fmt++; }
            else { while (isdigit((unsigned char)*fmt)) prec = prec * 10 + (*fmt++ - '0'); }
        }

        int lng = 0;
        if (*fmt == 'l') { lng = 1; fmt++; if (*fmt == 'l') { lng = 2; fmt++; } }
        else if (*fmt == 'z') { lng = 1; fmt++; }
        else if (*fmt == 'h') { fmt++; if (*fmt == 'h') fmt++; }

        char spec = *fmt ? *fmt++ : '\0';
        switch (spec) {
            case '%': fout_ch(o, '%'); break;
            case 'c': {
                char c = (char)va_arg(ap, int);
                fout_ch(o, c);
                break;
            }
            case 's': {
                const char *s = va_arg(ap, const char *);
                fout_str(o, s, width, prec, left);
                break;
            }
            case 'd':
            case 'i': {
                int64_t v = (lng >= 1) ? va_arg(ap, long) : (int64_t)va_arg(ap, int);
                bool neg = v < 0;
                uint64_t uv = neg ? (uint64_t)(-(v + 1)) + 1ULL : (uint64_t)v;
                fout_uint(o, uv, 10, false, neg, width, prec, zero, left);
                break;
            }
            case 'u': {
                uint64_t uv = (lng >= 1) ? va_arg(ap, unsigned long) : (uint64_t)va_arg(ap, unsigned int);
                fout_uint(o, uv, 10, false, false, width, prec, zero, left);
                break;
            }
            case 'x':
            case 'X': {
                uint64_t uv = (lng >= 1) ? va_arg(ap, unsigned long) : (uint64_t)va_arg(ap, unsigned int);
                fout_uint(o, uv, 16, spec == 'X', false, width, prec, zero, left);
                break;
            }
            case 'p': {
                uint64_t uv = (uint64_t)(uintptr_t)va_arg(ap, void *);
                fout_ch(o, '0'); fout_ch(o, 'x');
                fout_uint(o, uv, 16, false, false, 0, -1, false, false);
                break;
            }
            default:
                fout_ch(o, '%');
                if (spec) fout_ch(o, spec);
                break;
        }
    }
    if (!o->to_log && o->buf && o->cap > 0) {
        size_t end = o->len < o->cap ? o->len : (o->cap - 1);
        o->buf[end] = '\0';
    }
    return (int)o->len;
}

int vsnprintf(char *buf, size_t size, const char *fmt, va_list ap)
{
    fmt_out_t o = { buf, size, 0, false };
    return do_vformat(&o, fmt, ap);
}

int snprintf(char *buf, size_t size, const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    int r = vsnprintf(buf, size, fmt, ap);
    va_end(ap);
    return r;
}

int vsprintf(char *buf, const char *fmt, va_list ap)
{
    return vsnprintf(buf, (size_t)0x7fffffff, fmt, ap);
}

int sprintf(char *buf, const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    int r = vsnprintf(buf, (size_t)0x7fffffff, fmt, ap);
    va_end(ap);
    return r;
}

int vprintf(const char *fmt, va_list ap)
{
    fmt_out_t o = { NULL, 0, 0, true };
    return do_vformat(&o, fmt, ap);
}

int printf(const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    int r = vprintf(fmt, ap);
    va_end(ap);
    return r;
}

int vfprintf(FILE *fp, const char *fmt, va_list ap)
{
    (void)fp;
    return vprintf(fmt, ap);
}

int fprintf(FILE *fp, const char *fmt, ...)
{
    (void)fp;
    va_list ap;
    va_start(ap, fmt);
    int r = vprintf(fmt, ap);
    va_end(ap);
    return r;
}

int puts(const char *s)
{
    while (*s) log_putc(*s++);
    log_putc('\n');
    return 1;
}

int putchar(int c) { log_putc((char)c); return c; }

/* Minimal sscanf supporting %i, %d, %u, %x, %s, %c */
int sscanf(const char *str, const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    int matched = 0;
    const char *s = str;
    while (*fmt && *s) {
        if (isspace((unsigned char)*fmt)) {
            while (isspace((unsigned char)*s)) s++;
            fmt++;
            continue;
        }
        if (*fmt != '%') {
            if (*s != *fmt) break;
            s++; fmt++;
            continue;
        }
        fmt++;
        int width = 0;
        while (isdigit((unsigned char)*fmt)) width = width * 10 + (*fmt++ - '0');
        if (*fmt == 'l') fmt++;
        char spec = *fmt++;
        if (spec == 'd' || spec == 'i' || spec == 'u' || spec == 'x' || spec == 'X') {
            while (isspace((unsigned char)*s)) s++;
            char *end = NULL;
            int base = (spec == 'x' || spec == 'X') ? 16 : (spec == 'i' ? 0 : 10);
            long v = strtol(s, &end, base);
            if (end == s) break;
            *va_arg(ap, int *) = (int)v;
            s = end;
            matched++;
        } else if (spec == 's') {
            while (isspace((unsigned char)*s)) s++;
            char *dst = va_arg(ap, char *);
            int cnt = 0;
            while (*s && !isspace((unsigned char)*s) && (width == 0 || cnt < width)) {
                *dst++ = *s++;
                cnt++;
            }
            *dst = '\0';
            if (cnt == 0) break;
            matched++;
        } else if (spec == 'c') {
            *va_arg(ap, char *) = *s++;
            matched++;
        } else {
            break;
        }
    }
    va_end(ap);
    return matched;
}

int fscanf(FILE *fp, const char *fmt, ...) { (void)fp; (void)fmt; return EOF; }

/* ---------- Minimal in-memory FILE VFS for WAD + stdio ---------- */
struct s5ii_FILE {
    int            kind; /* 0 = console, 1 = mem_wad */
    const uint8_t *data;
    size_t         size;
    size_t         pos;
};

static struct s5ii_FILE g_stdin_f  = { 0, NULL, 0, 0 };
static struct s5ii_FILE g_stdout_f = { 0, NULL, 0, 0 };
static struct s5ii_FILE g_stderr_f = { 0, NULL, 0, 0 };
FILE *stdin  = &g_stdin_f;
FILE *stdout = &g_stdout_f;
FILE *stderr = &g_stderr_f;

static bool is_wad_path(const char *path)
{
    if (!path) return false;
    const char *base = strrchr(path, '/');
    const char *bs = strrchr(path, '\\');
    if (bs && (!base || bs > base)) base = bs;
    base = base ? (base + 1) : path;
    return strcasecmp(base, "freedoom1.wad") == 0 ||
           strcasecmp(base, "FREEDOOM.WAD") == 0;
}

FILE *fopen(const char *path, const char *mode)
{
    if (!path || !mode) return NULL;
    if (mode[0] == 'r' && is_wad_path(path) && g_s5ii_wad_base && g_s5ii_wad_size > 0) {
        FILE *f = (FILE *)malloc(sizeof(FILE));
        if (!f) return NULL;
        f->kind = 1;
        f->data = g_s5ii_wad_base;
        f->size = g_s5ii_wad_size;
        f->pos  = 0;
        return f;
    }
    errno = ENOENT;
    return NULL;
}

int fclose(FILE *fp)
{
    if (!fp || fp->kind == 0) return 0;
    free(fp);
    return 0;
}

size_t fread(void *ptr, size_t size, size_t nmemb, FILE *fp)
{
    if (!fp || fp->kind != 1 || size == 0 || nmemb == 0) return 0;
    size_t want = size * nmemb;
    size_t avail = (fp->pos < fp->size) ? (fp->size - fp->pos) : 0;
    if (want > avail) want = avail;
    size_t items = want / size;
    size_t bytes = items * size;
    if (bytes > 0) {
        memcpy(ptr, fp->data + fp->pos, bytes);
        fp->pos += bytes;
    }
    return items;
}

size_t fwrite(const void *ptr, size_t size, size_t nmemb, FILE *fp)
{
    size_t total = size * nmemb;
    if (fp == stdout || fp == stderr) {
        const char *p = (const char *)ptr;
        for (size_t i = 0; i < total; i++) log_putc(p[i]);
        return nmemb;
    }
    return 0;
}

int fseek(FILE *fp, long offset, int whence)
{
    if (!fp || fp->kind != 1) return -1;
    long npos = 0;
    if (whence == SEEK_SET) npos = offset;
    else if (whence == SEEK_CUR) npos = (long)fp->pos + offset;
    else if (whence == SEEK_END) npos = (long)fp->size + offset;
    else return -1;
    if (npos < 0) npos = 0;
    if ((size_t)npos > fp->size) npos = (long)fp->size;
    fp->pos = (size_t)npos;
    return 0;
}

long ftell(FILE *fp)
{
    if (!fp || fp->kind != 1) return -1;
    return (long)fp->pos;
}

int feof(FILE *fp)   { return (!fp || fp->kind != 1) ? 1 : (fp->pos >= fp->size); }
int ferror(FILE *fp) { (void)fp; return 0; }
int fflush(FILE *fp) { (void)fp; return 0; }

int fgetc(FILE *fp)
{
    if (!fp || fp->kind != 1 || fp->pos >= fp->size) return EOF;
    return fp->data[fp->pos++];
}

char *fgets(char *s, int size, FILE *fp)
{
    if (!s || size <= 0 || !fp || fp->kind != 1) return NULL;
    int i = 0;
    while (i + 1 < size) {
        int c = fgetc(fp);
        if (c == EOF) break;
        s[i++] = (char)c;
        if (c == '\n') break;
    }
    if (i == 0) return NULL;
    s[i] = '\0';
    return s;
}

int fputc(int c, FILE *fp)
{
    if (fp == stdout || fp == stderr) log_putc((char)c);
    return c;
}

int fputs(const char *s, FILE *fp)
{
    if (fp == stdout || fp == stderr) {
        while (*s) log_putc(*s++);
    }
    return 1;
}

int remove(const char *path) { (void)path; return -1; }
int rename(const char *o, const char *n) { (void)o; (void)n; return -1; }

int stat(const char *path, struct stat *st)
{
    if (is_wad_path(path) && g_s5ii_wad_base && g_s5ii_wad_size > 0) {
        if (st) {
            st->st_size = g_s5ii_wad_size;
            st->st_mode = S_IFREG | 0444;
        }
        return 0;
    }
    errno = ENOENT;
    return -1;
}

int mkdir(const char *path, mode_t mode) { (void)path; (void)mode; return -1; }

int access(const char *path, int mode)
{
    (void)mode;
    if (is_wad_path(path) && g_s5ii_wad_base && g_s5ii_wad_size > 0)
        return 0;
    errno = ENOENT;
    return -1;
}

int isatty(int fd) { (void)fd; return 1; }
int unlink(const char *path) { (void)path; return -1; }

int usleep(unsigned int usec)
{
    uint64_t ticks = ((uint64_t)usec * (S5II_CNTVCT_HZ / 1000000UL));
    uint64_t end = s5ii_cntvct() + ticks;
    while (s5ii_cntvct() < end) {}
    return 0;
}

unsigned int sleep(unsigned int sec)
{
    usleep(sec * 1000000U);
    return 0;
}
