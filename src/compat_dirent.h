/*
 * compat_dirent.h —— 给 MSVC 用的 dirent 垫片
 *
 * POSIX 的 opendir/readdir/closedir 只有 mingw 有;MSVC 没有。
 * 这里用 Win32 的 FindFirstFile/FindNextFile 实现同样三个函数,
 * 只够我们的用途(列目录里以 .clsp 结尾的文件)。
 *
 * 只在 _MSC_VER 下生效,其它编译器仍然用系统的 <dirent.h>。
 */
#pragma once
#ifdef _MSC_VER

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

struct dirent {
    char d_name[MAX_PATH];
};

typedef struct DIR_ {
    HANDLE           h;
    WIN32_FIND_DATAA fd;
    int              first;
    struct dirent    de;
} DIR;

static inline DIR *opendir(const char *path)
{
    char pattern[MAX_PATH * 2];
    snprintf(pattern, sizeof pattern, "%s\\*", path);

    DIR *d = (DIR *)calloc(1, sizeof(DIR));
    if (!d) return NULL;
    d->h = FindFirstFileA(pattern, &d->fd);
    if (d->h == INVALID_HANDLE_VALUE) { free(d); return NULL; }
    d->first = 1;
    return d;
}

static inline struct dirent *readdir(DIR *d)
{
    if (!d) return NULL;
    if (d->first) d->first = 0;
    else if (!FindNextFileA(d->h, &d->fd)) return NULL;
    strncpy(d->de.d_name, d->fd.cFileName, MAX_PATH - 1);
    d->de.d_name[MAX_PATH - 1] = 0;
    return &d->de;
}

static inline int closedir(DIR *d)
{
    if (!d) return -1;
    FindClose(d->h);
    free(d);
    return 0;
}

#endif /* _MSC_VER */
