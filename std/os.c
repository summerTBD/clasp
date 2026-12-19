/*
 * os.c — minimal C ABI OS shim for clasp self-hosting tools.
 *
 * Two implementations in one file:
 *   _WIN32 : Win32 A APIs + CRT _spawnv/_spawnvp + _stat/_mkdir
 *   POSIX  : stat/mkdir/opendir/readdir + fork/execvp/waitpid
 *
 * C11, no dependencies beyond the platform C library. Keep the surface flat:
 * claspmake's C++ OS boundary maps 1:1 to these functions.
 */
#if !defined(_WIN32) && !defined(_POSIX_C_SOURCE)
#define _POSIX_C_SOURCE 200809L
#endif
#define _CRT_SECURE_NO_WARNINGS
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <direct.h>
#include <errno.h>
#include <io.h>
#include <process.h>
#include <sys/stat.h>
#else
#include <dirent.h>
#include <errno.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>
#endif
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
static int cm_is_dir_impl(const char *path)
{
    DWORD a = GetFileAttributesA(path);
    return a != INVALID_FILE_ATTRIBUTES && (a & FILE_ATTRIBUTE_DIRECTORY) != 0;
}

int cm_path_exists(const char *path)
{
    if (!path || !*path) return 0;
    return GetFileAttributesA(path) != INVALID_FILE_ATTRIBUTES;
}

int cm_is_dir(const char *path)
{
    if (!path || !*path) return 0;
    return cm_is_dir_impl(path);
}

long long cm_mtime_ns(const char *path)
{
    WIN32_FILE_ATTRIBUTE_DATA d;
    if (!path || !GetFileAttributesExA(path, GetFileExInfoStandard, &d)) return -1;
    ULONGLONG ticks = ((ULONGLONG)d.ftLastWriteTime.dwHighDateTime << 32) |
                      (ULONGLONG)d.ftLastWriteTime.dwLowDateTime;
    const ULONGLONG epoch = 116444736000000000ULL; /* 1970-01-01 in FILETIME */
    if (ticks < epoch) return -1;
    return (long long)((ticks - epoch) * 100ULL);
}

static int cm_mkdir_one(const char *path)
{
    if (_mkdir(path) == 0) return 0;
    return (errno == EEXIST && cm_is_dir_impl(path)) ? 0 : -1;
}

#else /* POSIX */

static int cm_is_dir_impl(const char *path)
{
    struct stat st;
    return stat(path, &st) == 0 && S_ISDIR(st.st_mode);
}

int cm_path_exists(const char *path)
{
    struct stat st;
    return path && *path && stat(path, &st) == 0;
}

int cm_is_dir(const char *path)
{
    return path && *path && cm_is_dir_impl(path);
}

long long cm_mtime_ns(const char *path)
{
    struct stat st;
    if (!path || stat(path, &st) != 0) return -1;
#if defined(__APPLE__)
    return (long long)st.st_mtimespec.tv_sec * 1000000000LL + (long long)st.st_mtimespec.tv_nsec;
#else
    return (long long)st.st_mtim.tv_sec * 1000000000LL + (long long)st.st_mtim.tv_nsec;
#endif
}

static int cm_mkdir_one(const char *path)
{
    if (mkdir(path, 0755) == 0) return 0;
    return (errno == EEXIST && cm_is_dir_impl(path)) ? 0 : -1;
}

#endif

int cm_mkdirs(const char *path)
{
    if (!path || !*path) return -1;
    size_t n = strlen(path);
    char *tmp = (char *)malloc(n + 1);
    if (!tmp) return -1;
    memcpy(tmp, path, n + 1);
    while (n > 1 && (tmp[n - 1] == '/' || tmp[n - 1] == '\\')) tmp[--n] = 0;
    for (size_t i = 1; i < n; i++) {
        if (tmp[i] != '/' && tmp[i] != '\\') continue;
        char sep = tmp[i];
        tmp[i] = 0;
        size_t part_len = strlen(tmp);
        int skip = (part_len == 0) || (part_len == 2 && tmp[1] == ':');
        if (!skip && !cm_is_dir_impl(tmp) && cm_mkdir_one(tmp) != 0) {
            free(tmp);
            return -1;
        }
        tmp[i] = sep;
    }
    int rc = (cm_is_dir_impl(tmp) || cm_mkdir_one(tmp) == 0) ? 0 : -1;
    free(tmp);
    return rc;
}

int cm_remove_file(const char *path)
{
    if (!path || !*path) return -1;
#ifdef _WIN32
    return _unlink(path) == 0 ? 0 : -1;
#else
    return unlink(path) == 0 ? 0 : -1;
#endif
}

int cm_getcwd(char *buf, int cap)
{
    if (!buf || cap <= 0) return -1;
#ifdef _WIN32
    return _getcwd(buf, cap) ? 0 : -1;
#else
    return getcwd(buf, (size_t)cap) ? 0 : -1;
#endif
}

int cm_chdir(const char *path)
{
    if (!path || !*path) return -1;
#ifdef _WIN32
    return _chdir(path) == 0 ? 0 : -1;
#else
    return chdir(path) == 0 ? 0 : -1;
#endif
}

typedef struct CmDir {
#ifdef _WIN32
    HANDLE handle;
    WIN32_FIND_DATAA data;
    int first;
#else
    DIR *dir;
    char *path;
#endif
} CmDir;

void *cm_dir_open(const char *path)
{
    if (!path || !*path) return NULL;
#ifdef _WIN32
    size_t n = strlen(path);
    char *pat = (char *)malloc(n + 3);
    if (!pat) return NULL;
    memcpy(pat, path, n);
    size_t p = n;
    if (p > 0 && pat[p - 1] != '/' && pat[p - 1] != '\\') pat[p++] = '\\';
    pat[p++] = '*';
    pat[p] = 0;
    CmDir *d = (CmDir *)malloc(sizeof(CmDir));
    if (!d) { free(pat); return NULL; }
    d->handle = FindFirstFileA(pat, &d->data);
    free(pat);
    if (d->handle == INVALID_HANDLE_VALUE) { free(d); return NULL; }
    d->first = 1;
    return d;
#else
    DIR *dir = opendir(path);
    if (!dir) return NULL;
    CmDir *d = (CmDir *)malloc(sizeof(CmDir));
    if (!d) { closedir(dir); return NULL; }
    d->dir = dir;
    d->path = (char *)malloc(strlen(path) + 1);
    if (!d->path) { closedir(dir); free(d); return NULL; }
    strcpy(d->path, path);
    return d;
#endif
}

int cm_dir_next(void *handle, char *name, int cap, int *is_dir)
{
    if (!handle || !name || cap <= 0 || !is_dir) return -1;
    CmDir *d = (CmDir *)handle;
    name[0] = 0;
    *is_dir = 0;
#ifdef _WIN32
    for (;;) {
        if (d->first) {
            d->first = 0;
        } else if (!FindNextFileA(d->handle, &d->data)) {
            return GetLastError() == ERROR_NO_MORE_FILES ? 0 : -1;
        }
        if (strcmp(d->data.cFileName, ".") == 0 || strcmp(d->data.cFileName, "..") == 0) continue;
        snprintf(name, (size_t)cap, "%s", d->data.cFileName);
        *is_dir = (d->data.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
        return 1;
    }
#else
    for (;;) {
        struct dirent *e = readdir(d->dir);
        if (!e) return 0;
        if (strcmp(e->d_name, ".") == 0 || strcmp(e->d_name, "..") == 0) continue;
        snprintf(name, (size_t)cap, "%s", e->d_name);
        int dir = 0;
#ifdef DT_DIR
        if (e->d_type == DT_DIR) dir = 1;
        else if (e->d_type == DT_UNKNOWN) {
            struct stat st;
            size_t need = strlen(d->path) + strlen(e->d_name) + 2;
            char *full = (char *)malloc(need);
            if (full) {
                snprintf(full, need, "%s/%s", d->path, e->d_name);
                if (stat(full, &st) == 0 && S_ISDIR(st.st_mode)) dir = 1;
                free(full);
            }
        }
#else
        struct stat st;
        if (stat(e->d_name, &st) == 0 && S_ISDIR(st.st_mode)) dir = 1;
#endif
        *is_dir = dir;
        return 1;
    }
#endif
}

void cm_dir_close(void *handle)
{
    if (!handle) return;
    CmDir *d = (CmDir *)handle;
#ifdef _WIN32
    FindClose(d->handle);
#else
    closedir(d->dir);
    free(d->path);
#endif
    free(d);
}

int cm_system(const char *command)
{
    if (!command) return -1;
    int rc = system(command);
    if (rc == -1) return -1;
#ifdef _WIN32
    return rc;
#else
    if (WIFEXITED(rc)) return WEXITSTATUS(rc);
    if (WIFSIGNALED(rc)) return 128 + WTERMSIG(rc);
    return rc;
#endif
}

#ifdef _WIN32
/* _spawnv joins argv with spaces without quoting; quote arguments ourselves
 * (the standard MSVC CRT command-line quoting rules). */
static char *cm_win_quote(const char *arg)
{
    size_t n = strlen(arg);
    int need_quote = (n == 0);
    for (size_t i = 0; i < n; i++) {
        if (arg[i] == ' ' || arg[i] == '\t' || arg[i] == '"') { need_quote = 1; break; }
    }
    if (!need_quote) {
        char *copy = (char *)malloc(n + 1);
        if (copy) memcpy(copy, arg, n + 1);
        return copy;
    }
    char *out = (char *)malloc(n * 2 + 4);
    if (!out) return NULL;
    char *p = out;
    *p++ = '"';
    size_t backslashes = 0;
    for (size_t i = 0; i < n; i++) {
        char c = arg[i];
        if (c == '\\') { backslashes++; continue; }
        if (c == '"') {
            for (size_t k = 0; k < backslashes * 2; k++) *p++ = '\\';
            backslashes = 0;
            *p++ = '\\';
            *p++ = '"';
            continue;
        }
        while (backslashes > 0) { *p++ = '\\'; backslashes--; }
        *p++ = c;
    }
    for (size_t k = 0; k < backslashes * 2; k++) *p++ = '\\';
    *p++ = '"';
    *p = 0;
    return out;
}
#endif

int cm_spawn(const char *const *argv, int *exit_code)
{
    if (!argv || !argv[0] || !*argv[0] || !exit_code) return -1;
    int argc = 0;
    while (argv[argc]) argc++;
#ifdef _WIN32
    char **q = (char **)malloc(sizeof(char *) * (size_t)(argc + 1));
    if (!q) return -1;
    q[0] = (char *)argv[0];
    for (int i = 1; i < argc; i++) {
        q[i] = cm_win_quote(argv[i]);
        if (!q[i]) {
            for (int k = 1; k < i; k++) free(q[k]);
            free(q);
            return -1;
        }
    }
    q[argc] = NULL;
    int has_sep = strchr(argv[0], '/') != NULL || strchr(argv[0], '\\') != NULL;
    intptr_t rc = has_sep ? _spawnv(_P_WAIT, argv[0], (const char *const *)q)
                          : _spawnvp(_P_WAIT, argv[0], (const char *const *)q);
    for (int i = 1; i < argc; i++) free(q[i]);
    free(q);
    if (rc < 0) return -1;
    *exit_code = (int)rc;
    return 0;
#else
    pid_t pid = fork();
    if (pid < 0) return -1;
    if (pid == 0) {
        execvp(argv[0], (char *const *)argv);
        _exit(127);
    }
    int status = 0;
    while (waitpid(pid, &status, 0) < 0) {
        if (errno == EINTR) continue;
        return -1;
    }
    if (WIFEXITED(status)) *exit_code = WEXITSTATUS(status);
    else if (WIFSIGNALED(status)) *exit_code = 128 + WTERMSIG(status);
    else *exit_code = status;
    return 0;
#endif
}
