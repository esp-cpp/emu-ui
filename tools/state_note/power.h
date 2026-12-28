// test.cpp's: the writes (and the files opened for them) go through the test
#pragma once
#include <cstdio>
#include <fcntl.h>
#include <unistd.h>
int power_open(const char *path, int flags, int mode = 0);
long power_write(int fd, const void *p, size_t n);
#define open power_open
#define write power_write
