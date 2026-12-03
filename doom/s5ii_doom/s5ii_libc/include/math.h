#ifndef _S5II_MATH_H
#define _S5II_MATH_H

/* Doom uses fixed-point math; fabs/floor/etc. are unused under S5II_NO_FLOAT */
static inline double fabs(double x) { return x < 0.0 ? -x : x; }

#endif
