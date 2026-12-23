/* Part of the C library that an isolated CFW app may use. See docs/apps.md. */
#ifndef CFW_LIBC_CTYPE_H
#define CFW_LIBC_CTYPE_H
int isalnum(int c); int isalpha(int c); int isdigit(int c); int isspace(int c); int isxdigit(int c);
int tolower(int c); int toupper(int c);
#endif
