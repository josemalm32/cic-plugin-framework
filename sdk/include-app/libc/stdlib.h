/* Part of the C library that an isolated CFW app may use. See docs/apps.md. */
#ifndef CFW_LIBC_STDLIB_H
#define CFW_LIBC_STDLIB_H
#include <stddef.h>
void *malloc(size_t n);
void *calloc(size_t n, size_t size);
void *realloc(void *p, size_t n);
void free(void *p);
void abort(void) __attribute__((noreturn));
int abs(int v);
int atoi(const char *s);
long strtol(const char *s, char **end, int base);
unsigned long strtoul(const char *s, char **end, int base);
double strtod(const char *s, char **end);
void qsort(void *base, size_t n, size_t size, int (*compare)(const void *, const void *));
#endif
