#ifndef _S5II_UNISTD_H
#define _S5II_UNISTD_H

#include <sys/types.h>

#define F_OK 0
#define R_OK 4
#define W_OK 2
#define X_OK 1

int access(const char *path, int mode);
int isatty(int fd);
int usleep(unsigned int usec);
unsigned int sleep(unsigned int sec);
int unlink(const char *path);

#endif
