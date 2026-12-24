#include "libufdt_sysdeps.h"
#include <stdint.h>
#include <stdarg.h>

extern void *memcpy(void *dst, const void *src, size_t n);
extern void *memset(void *s, int c, size_t n);
extern int memcmp(const void *a, const void *b, size_t n);
extern void *memchr(const void *s, int c, size_t n);
extern size_t strlen(const char *s);
extern char *strchr(const char *s, int c);
extern unsigned long strtoul(const char *nptr, char **endptr, int base);
extern int strcmp(const char *a, const char *b);
extern int strncmp(const char *a, const char *b, size_t n);
extern void fb_printf(const char *fmt, ...);

#define UFDT_HEAP_BASE 0xa1000000ULL
#define UFDT_HEAP_SIZE (0xa2000000ULL - UFDT_HEAP_BASE)

static uintptr_t heap_ptr;
static uintptr_t heap_end;

void ufdt_heap_reset(void)
{
	heap_ptr = (uintptr_t)UFDT_HEAP_BASE;
	heap_end = heap_ptr + (uintptr_t)UFDT_HEAP_SIZE;
}

void *dto_malloc(size_t size)
{
	uintptr_t p, n;

	if (!heap_ptr)
		ufdt_heap_reset();
	p = (heap_ptr + 15u) & ~(uintptr_t)15u;
	n = p + size;
	if (n < p || n > heap_end)
		return 0;
	heap_ptr = n;
	return (void *)p;
}

void dto_free(void *ptr)
{
	(void)ptr;
}

int dto_print(const char *fmt, ...)
{
	/* ufdt ERROR/DEBUG: no full vprintf, print a marker plus fmt. */
	(void)fmt;
	fb_printf("ufdt: %s", fmt ? fmt : "?");
	return 0;
}

char *dto_strchr(const char *s, int c) { return strchr(s, c); }
unsigned long int dto_strtoul(const char *nptr, char **endptr, int base)
{ return strtoul(nptr, endptr, base); }
size_t dto_strlen(const char *s) { return strlen(s); }
int dto_memcmp(const void *lhs, const void *rhs, size_t n) { return memcmp(lhs, rhs, n); }
void *dto_memcpy(void *dest, const void *src, size_t n) { return memcpy(dest, src, n); }
int dto_strcmp(const char *s1, const char *s2) { return strcmp(s1, s2); }
int dto_strncmp(const char *s1, const char *s2, size_t n) { return strncmp(s1, s2, n); }
void *dto_memchr(const void *s, int c, size_t n) { return memchr(s, c, n); }
void *dto_memset(void *s, int c, size_t n) { return memset(s, c, n); }
