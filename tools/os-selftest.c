/* C-only smoke test for std/os.c. Useful on Linux CI before clasp itself
 * builds there:  cc -std=c11 tools/os-selftest.c -o os-selftest && ./os-selftest */
#include "../std/os.c"

static int check(int cond, const char *what)
{
    if (!cond) {
        fprintf(stderr, "os-selftest: FAIL %s\n", what);
        return 0;
    }
    return 1;
}

int main(void)
{
    int ok = 1;
    const char *dir = "work/os_selftest/a/b";
    const char *file = "work/os_selftest/a/b/file.txt";
    ok &= check(cm_mkdirs(dir) == 0, "mkdirs");
    FILE *f = fopen(file, "wb");
    ok &= check(f != NULL, "fopen");
    if (f) { fwrite("hi", 1, 2, f); fclose(f); }
    ok &= check(cm_path_exists(file) == 1, "exists");
    ok &= check(cm_is_dir("work/os_selftest/a") == 1, "is_dir");
    ok &= check(cm_mtime_ns(file) > 0, "mtime");

    char cwd[1024];
    ok &= check(cm_getcwd(cwd, (int)sizeof cwd) == 0, "getcwd");
    ok &= check(cm_chdir("work/os_selftest/a") == 0, "chdir in");
    ok &= check(cm_chdir(cwd) == 0, "chdir back");

    void *d = cm_dir_open("work/os_selftest/a/b");
    char name[260];
    int isd = -1;
    ok &= check(d != NULL && cm_dir_next(d, name, (int)sizeof name, &isd) == 1, "dir_next");
    ok &= check(strcmp(name, "file.txt") == 0 && isd == 0, "dir entry");
    if (d) cm_dir_close(d);

    ok &= check(cm_system("exit 0") == 0, "system 0");
    ok &= check(cm_system("exit 7") == 7, "system 7");

    const char *argv[5];
#ifdef _WIN32
    argv[0] = "cmd"; argv[1] = "/c"; argv[2] = "exit"; argv[3] = "5"; argv[4] = NULL;
#else
    argv[0] = "sh"; argv[1] = "-c"; argv[2] = "exit 5"; argv[3] = NULL; argv[4] = NULL;
#endif
    int code = -1;
    ok &= check(cm_spawn(argv, &code) == 0 && code == 5, "spawn");
    ok &= check(cm_remove_file(file) == 0, "remove");
    ok &= check(cm_path_exists(file) == 0, "after remove");
    if (ok) printf("OS-SELFTEST OK\n");
    return ok ? 0 : 1;
}
