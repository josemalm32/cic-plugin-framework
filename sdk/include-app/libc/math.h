/* Part of the C library that an isolated CFW app may use. See docs/apps.md. */
#ifndef CFW_LIBC_MATH_H
#define CFW_LIBC_MATH_H
#define isfinite(x) __builtin_isfinite(x)
#define isnan(x) __builtin_isnan(x)
#define M_PI 3.14159265358979323846
double fabs(double);  double floor(double); double ceil(double);  double sqrt(double);
double sin(double);   double cos(double);   double tan(double);
double asin(double);  double acos(double);  double atan(double);  double atan2(double, double);
double exp(double);   double log(double);   double log10(double); double pow(double, double);
double fmod(double, double);
#endif
