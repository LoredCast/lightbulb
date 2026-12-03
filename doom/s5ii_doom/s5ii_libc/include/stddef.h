#ifndef _S5II_STDDEF_H
#define _S5II_STDDEF_H

typedef unsigned long size_t;
typedef long          ptrdiff_t;
typedef long          ssize_t;

#ifndef NULL
#define NULL ((void *)0)
#endif

#define offsetof(type, member) __builtin_offsetof(type, member)

#endif
