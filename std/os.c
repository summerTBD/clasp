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
#include <fcntl.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>
#endif
#include <stdio.h>
#include <stdint.h>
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
        /* d_type is optional (DT_UNKNOWN/absent on some filesystems), and
         * DT_DIR may be an enum rather than a macro under strict POSIX.
         * Always stat the full path so directory flags are portable. */
        size_t need = strlen(d->path) + strlen(e->d_name) + 2;
        char *full = (char *)malloc(need);
        if (full) {
            struct stat st;
            snprintf(full, need, "%s/%s", d->path, e->d_name);
            if (stat(full, &st) == 0 && S_ISDIR(st.st_mode)) dir = 1;
            free(full);
        }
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

/* ---- raw OS file handles (no C stdio FILE involved) ---------------------
 * The high-level std/file.clsp File class owns one of these opaque handles
 * and adds buffering, line splitting, EOF/error state and seek bookkeeping.
 * mode: 0 = read existing, 1 = write (create/truncate), 2 = append (create).
 * whence: 0 = set, 1 = current, 2 = end. Returns <0 on error. */

void *cm_file_open(const char *path, int mode)
{
    if (!path || !*path) { errno = EINVAL; return NULL; }
#ifdef _WIN32
    DWORD access;
    DWORD disposition;
    if (mode == 0) {
        access = GENERIC_READ;
        disposition = OPEN_EXISTING;
    } else if (mode == 1) {
        access = GENERIC_WRITE;
        disposition = CREATE_ALWAYS;
    } else if (mode == 2) {
        access = GENERIC_WRITE;
        disposition = OPEN_ALWAYS;
    } else {
        errno = EINVAL;
        return NULL;
    }
    HANDLE h = CreateFileA(path, access,
                           FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                           NULL, disposition, FILE_ATTRIBUTE_NORMAL, NULL);
    if (h == INVALID_HANDLE_VALUE) return NULL;
    if (mode == 2) {
        LARGE_INTEGER zero;
        zero.QuadPart = 0;
        SetFilePointerEx(h, zero, NULL, FILE_END);
    }
    return (void *)h;
#else
    int flags;
    if (mode == 0) flags = O_RDONLY;
    else if (mode == 1) flags = O_WRONLY | O_CREAT | O_TRUNC;
    else if (mode == 2) flags = O_WRONLY | O_CREAT | O_APPEND;
    else { errno = EINVAL; return NULL; }
    int fd;
    do { fd = open(path, flags, 0644); } while (fd < 0 && errno == EINTR);
    if (fd < 0) return NULL;
    /* fd 0 is a valid descriptor, so encode fd+1 to reserve NULL for errors. */
    return (void *)(intptr_t)(fd + 1);
#endif
}

static int cm_file_raw_fd(const void *h)
{
#ifdef _WIN32
    (void)h;
    return -1;
#else
    return (int)((intptr_t)h) - 1;
#endif
}

long long cm_file_read(void *h, void *buf, long long n)
{
    if (!h || !buf || n < 0) return -1;
    if (n == 0) return 0;
    char *p = (char *)buf;
#ifdef _WIN32
    /* One ReadFile = whatever is available now.  Do not loop until the
     * buffer is full: on a pipe or console that would wait for EOF (Ctrl+Z /
     * Ctrl+C) and make read_line unable to return the first line immediately.
     * A regular file returns up to n bytes; a pipe returns the bytes currently
     * written.  The buffer layer calls us again when it needs more. */
    DWORD want = (DWORD)(n > 0x40000000LL ? 0x40000000LL : n);
    DWORD got = 0;
    if (!ReadFile((HANDLE)h, p, want, &got, NULL)) {
        DWORD err = GetLastError();
        /* Anonymous pipes report a closed writer as ERROR_BROKEN_PIPE
         * instead of returning success with 0 bytes (file EOF does that). */
        if (err == ERROR_BROKEN_PIPE || err == ERROR_HANDLE_EOF) return 0;
        return -1;
    }
    return (long long)got;
#else
    int fd = cm_file_raw_fd(h);
    /* One read(): return what is available (line-buffered pipe/terminal can
     * give less than requested); do not block waiting to fill the buffer. */
    size_t want = n > 0x40000000LL ? 0x40000000u : (size_t)n;
    ssize_t got;
    do { got = read(fd, p, want); } while (got < 0 && errno == EINTR);
    if (got < 0) return -1;
    return (long long)got;
#endif
}

long long cm_file_write(void *h, const void *buf, long long n)
{
    if (!h || !buf || n < 0) return -1;
    if (n == 0) return 0;
    const char *p = (const char *)buf;
    long long total = 0;
#ifdef _WIN32
    while (total < n) {
        long long left = n - total;
        DWORD want = (DWORD)(left > 0x40000000LL ? 0x40000000LL : left);
        DWORD wrote = 0;
        if (!WriteFile((HANDLE)h, p + total, want, &wrote, NULL)) {
            return total > 0 ? total : -1;
        }
        if (wrote == 0) return total > 0 ? total : -1;
        total += (long long)wrote;
    }
#else
    int fd = cm_file_raw_fd(h);
    while (total < n) {
        long long left = n - total;
        size_t want = left > 0x40000000LL ? 0x40000000u : (size_t)left;
        ssize_t wrote = write(fd, p + total, want);
        if (wrote < 0) {
            if (errno == EINTR) continue;
            return total > 0 ? total : -1;
        }
        if (wrote == 0) return total > 0 ? total : -1;
        total += (long long)wrote;
    }
#endif
    return total;
}

int cm_file_close(void *h)
{
    if (!h) return -1;
#ifdef _WIN32
    return CloseHandle((HANDLE)h) ? 0 : -1;
#else
    int fd = cm_file_raw_fd(h);
    int rc;
    do { rc = close(fd); } while (rc < 0 && errno == EINTR);
    return rc == 0 ? 0 : -1;
#endif
}

long long cm_file_seek(void *h, long long off, int whence)
{
    if (!h) return -1;
#ifdef _WIN32
    DWORD method;
    if (whence == 0) method = FILE_BEGIN;
    else if (whence == 1) method = FILE_CURRENT;
    else if (whence == 2) method = FILE_END;
    else { errno = EINVAL; return -1; }
    LARGE_INTEGER dist;
    dist.QuadPart = off;
    LARGE_INTEGER pos;
    if (!SetFilePointerEx((HANDLE)h, dist, &pos, method)) return -1;
    return (long long)pos.QuadPart;
#else
    int fd = cm_file_raw_fd(h);
    int w;
    if (whence == 0) w = SEEK_SET;
    else if (whence == 1) w = SEEK_CUR;
    else if (whence == 2) w = SEEK_END;
    else { errno = EINVAL; return -1; }
    off_t rc;
    do { rc = lseek(fd, (off_t)off, w); } while (rc < 0 && errno == EINTR);
    return rc < 0 ? -1 : (long long)rc;
#endif
}

long long cm_file_tell(void *h)
{
    return cm_file_seek(h, 0, 1);
}

long long cm_file_size(void *h)
{
    if (!h) return -1;
#ifdef _WIN32
    LARGE_INTEGER sz;
    if (!GetFileSizeEx((HANDLE)h, &sz)) return -1;
    return (long long)sz.QuadPart;
#else
    struct stat st;
    if (fstat(cm_file_raw_fd(h), &st) != 0) return -1;
    return (long long)st.st_size;
#endif
}

int cm_file_flush(void *h)
{
    if (!h) return -1;
#ifdef _WIN32
    return FlushFileBuffers((HANDLE)h) ? 0 : -1;
#else
    return fsync(cm_file_raw_fd(h)) == 0 ? 0 : -1;
#endif
}

/* Standard streams as raw OS handles.  Unlike fopen(stdin) these are owned by
 * the process/runtime: File.open_stdin/out/err mark them non-owned so close()
 * only releases the user-space read buffer and never closes fd 0/1/2. */
void *cm_file_stdin(void)
{
#ifdef _WIN32
    HANDLE h = GetStdHandle(STD_INPUT_HANDLE);
    return (h == NULL || h == INVALID_HANDLE_VALUE) ? NULL : (void *)h;
#else
    return (void *)(intptr_t)(0 + 1);
#endif
}

void *cm_file_stdout(void)
{
#ifdef _WIN32
    HANDLE h = GetStdHandle(STD_OUTPUT_HANDLE);
    return (h == NULL || h == INVALID_HANDLE_VALUE) ? NULL : (void *)h;
#else
    return (void *)(intptr_t)(1 + 1);
#endif
}

void *cm_file_stderr(void)
{
#ifdef _WIN32
    HANDLE h = GetStdHandle(STD_ERROR_HANDLE);
    return (h == NULL || h == INVALID_HANDLE_VALUE) ? NULL : (void *)h;
#else
    return (void *)(intptr_t)(2 + 1);
#endif
}
