#ifndef _S5II_STDLIB_H
#define _S5II_STDLIB_H

#include <stddef.h>

void *malloc(size_t size);
void *calloc(size_t nmemb, size_t size);
void *realloc(void *ptr, size_t size);
void  free(void *ptr);

int           atoi(const char *s);
long          atol(const char *s);
long          strtol(const char *nptr, char **endptr, int base);
unsigned long strtoul(const char *nptr, char **endptr, int base);
int           abs(int x);
long          labs(long x);
int           rand(void);
void          srand(unsigned int seed);
void          qsort(void *base, size_t nmemb, size_t size,
                    int (*compar)(const void *, const void *));

char *getenv(const char *name);
void  exit(int status);
void  abort(void);
int   atexit(void (*func)(void));
int   system(const char *cmd);

#define EXIT_SUCCESS 0
#define EXIT_FAILURE 1
#define RAND_MAX     0x7fffffff

#endif
