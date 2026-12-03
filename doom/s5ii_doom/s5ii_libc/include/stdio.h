#ifndef _S5II_STDIO_H
#define _S5II_STDIO_H

#include <stddef.h>
#include <stdarg.h>

typedef struct s5ii_FILE FILE;

extern FILE *stdin;
extern FILE *stdout;
extern FILE *stderr;

#define EOF       (-1)
#define SEEK_SET  0
#define SEEK_CUR  1
#define SEEK_END  2
#define FILENAME_MAX 256

FILE  *fopen(const char *path, const char *mode);
int    fclose(FILE *fp);
size_t fread(void *ptr, size_t size, size_t nmemb, FILE *fp);
size_t fwrite(const void *ptr, size_t size, size_t nmemb, FILE *fp);
int    fseek(FILE *fp, long offset, int whence);
long   ftell(FILE *fp);
int    feof(FILE *fp);
int    ferror(FILE *fp);
int    fflush(FILE *fp);
int    fgetc(FILE *fp);
char  *fgets(char *s, int size, FILE *fp);
int    fputc(int c, FILE *fp);
int    fputs(const char *s, FILE *fp);
int    puts(const char *s);
int    putchar(int c);
int    remove(const char *path);
int    rename(const char *oldpath, const char *newpath);

int vsnprintf(char *buf, size_t size, const char *fmt, va_list ap);
int snprintf(char *buf, size_t size, const char *fmt, ...);
int vsprintf(char *buf, const char *fmt, va_list ap);
int sprintf(char *buf, const char *fmt, ...);
int vprintf(const char *fmt, va_list ap);
int printf(const char *fmt, ...);
int vfprintf(FILE *fp, const char *fmt, va_list ap);
int fprintf(FILE *fp, const char *fmt, ...);
int sscanf(const char *str, const char *fmt, ...);
int fscanf(FILE *fp, const char *fmt, ...);

#endif
