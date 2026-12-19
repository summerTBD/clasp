/*
 * 10_make.cpp —— `clasp make` 的最小转发器。
 *
 * 构建器的真正实现在独立项目 `D:\_project\ClaspLanguage\claspmake`。
 * clasp 只负责在项目目录、clasp.exe 旁边、../claspmake 和 PATH 中寻找它。
 */

#include <cstdlib>
#include <cstdio>
#include <cerrno>
#include <cstring>
#include <filesystem>
#include <string>
#include <vector>
#ifdef _WIN32
#include <process.h>
#else
#include <sys/wait.h>
#include <unistd.h>
#endif

static std::string make_exe_name(const char *base)
{
#ifdef _WIN32
    return std::string(base) + ".exe";
#else
    return std::string(base);
#endif
}

static std::string make_find_claspmake(const char *argv0)
{
    const char *env = getenv("CLASMAKE");
    if (env && *env && std::filesystem::exists(env)) return env;

    std::error_code ec;
    std::string make_name = make_exe_name("claspmake");
    std::vector<std::filesystem::path> candidates;
    candidates.push_back(std::filesystem::current_path(ec) / make_name);
    std::filesystem::path self = std::filesystem::absolute(argv0 ? argv0 : ".", ec);
    if (self.has_parent_path()) {
        std::filesystem::path dir = self.parent_path();
        candidates.push_back(dir / make_name);
        candidates.push_back(dir.parent_path() / "claspmake" / make_name);
        candidates.push_back(dir.parent_path() / "clasp" / make_name);
    }
    for (const auto &p : candidates) {
        if (std::filesystem::exists(p, ec)) return std::filesystem::absolute(p, ec).string();
    }
    /* 留给 PATH；找不到时 system 会给出明确失败。 */
    return make_name;
}

static int clasp_make_main(int argc, char **argv)
{
    std::string exe = make_find_claspmake(argc > 0 ? argv[0] : "clasp.exe");
    std::vector<const char *> av;
    av.push_back(exe.c_str());
    for (int i = 2; i < argc; i++) av.push_back(argv[i]);
    av.push_back(nullptr);
    int rc = -1;
#ifdef _WIN32
    bool has_path = exe.find('/') != std::string::npos || exe.find('\\') != std::string::npos;
    rc = has_path ? _spawnv(_P_WAIT, exe.c_str(), av.data())
                  : _spawnvp(_P_WAIT, exe.c_str(), av.data());
#else
    pid_t pid = fork();
    if (pid < 0) {
        rc = -1;
    } else if (pid == 0) {
        std::vector<char *> cargv;
        for (const char *p : av) cargv.push_back(const_cast<char *>(p));
        execvp(exe.c_str(), cargv.data());
        _exit(127);
    } else {
        int status = 0;
        while (waitpid(pid, &status, 0) < 0) {
            if (errno == EINTR) continue;
            status = -1;
            break;
        }
        if (status < 0) rc = -1;
        else if (WIFEXITED(status)) rc = WEXITSTATUS(status);
        else if (WIFSIGNALED(status)) rc = 128 + WTERMSIG(status);
        else rc = status;
    }
#endif
    if (rc != 0) {
        fprintf(stderr, "clasp: claspmake failed (or not found: %s)\n", exe.c_str());
    }
    return rc == 0 ? 0 : 1;
}
