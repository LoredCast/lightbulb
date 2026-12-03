#ifndef _S5II_STDBOOL_H
#define _S5II_STDBOOL_H

#ifndef __cplusplus
#if defined(__STDC_VERSION__) && __STDC_VERSION__ >= 202311L
/* bool, true, false are keywords in C23 */
#else
#define bool  _Bool
#define true  1
#define false 0
#endif
#define __bool_true_false_are_defined 1
#endif

#endif
