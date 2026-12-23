/* Text formatting only: files are cfw_file_* and the log is cfw_log. */
#ifndef CFW_LIBC_STDIO_H
#define CFW_LIBC_STDIO_H
#include <stdarg.h>
#include <stddef.h>
int snprintf(char *d, size_t n, const char *format, ...) __attribute__((format(printf, 3, 4)));
int sprintf(char *d, const char *format, ...) __attribute__((format(printf, 2, 3)));
int vsnprintf(char *d, size_t n, const char *format, va_list args);
int sscanf(const char *s, const char *format, ...) __attribute__((format(scanf, 2, 3)));
#endif
