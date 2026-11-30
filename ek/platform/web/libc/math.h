// The part of <math.h> vendored code uses on wasm (see stdlib.h here). Calls
// that aren't wasm instructions become imports js/ek_platform.js answers from Math.
#ifndef EK_WEB_MATH_H
#define EK_WEB_MATH_H
double ldexp(double x, int e);
double pow(double x, double y);
double frexp(double x, int *e);
double fabs(double x);
float powf(float x, float y);
#endif
