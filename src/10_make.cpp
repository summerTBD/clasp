/*
 * 10_make.cpp —— `clasp make` 的最小构建驱动。
 *
 * Claspfile 使用 TOML 风格的小子集：
 *   [project]
 *   name = "easedit"
 *   entry = "."
 *   output = "bin/easedit.exe"
 *   link = ["work/a.obj", "lib/foo.lib"]
 *   prebuild = ["prepare"]
 *   postbuild = ["install"]
 *
 *   [task prepare]
 *   run = pwsh -NoProfile -File tools/prepare.ps1
 */

#include <algorithm>
#include <cctype>
#include <filesystem>
#include <map>
#include <string>
#include <vector>

static int clasp_compile_main(int argc, char **argv);

struct MakeConfig {
    bool has_project = false;
    std::string name;
    std::string entry;
    std::string output;
    std::string link;
    std::vector<std::string> prebuild;
    std::vector<std::string> postbuild;
    std::map<std::string, std::string> tasks;
};

static std::string make_trim(std::string s)
{
    size_t a = 0, b = s.size();
    while (a < b && std::isspace((unsigned char)s[a])) a++;
    while (b > a && std::isspace((unsigned char)s[b - 1])) b--;
    return s.substr(a, b - a);
}

static std::string make_unquote(std::string s)
{
    s = make_trim(s);
    if (s.size() >= 2 && ((s.front() == '"' && s.back() == '"') ||
                          (s.front() == '\'' && s.back() == '\''))) {
        return s.substr(1, s.size() - 2);
    }
    return s;
}

static std::vector<std::string> make_array(const std::string &raw)
{
    std::vector<std::string> out;
    std::string s = make_trim(raw);
    if (s.size() < 2 || s.front() != '[' || s.back() != ']') {
        out.push_back(make_unquote(s));
        return out;
    }
    size_t i = 1;
    while (i + 1 < s.size()) {
        while (i + 1 < s.size() && (std::isspace((unsigned char)s[i]) || s[i] == ',')) i++;
        if (i + 1 >= s.size()) break;
        char quote = s[i] == '"' || s[i] == '\'' ? s[i] : 0;
        std::string item;
        if (quote) {
            i++;
            while (i + 1 < s.size() && s[i] != quote) {
                if (s[i] == '\\' && i + 1 < s.size()) {
                    i++;
                    item.push_back(s[i] == 'n' ? '\n' : s[i] == 't' ? '\t' : s[i]);
                } else {
                    item.push_back(s[i]);
                }
                i++;
            }
            if (i < s.size() && s[i] == quote) i++;
        } else {
            while (i + 1 < s.size() && s[i] != ',') item.push_back(s[i++]);
        }
        out.push_back(make_trim(item));
    }
    return out;
}

static std::string make_join_link(const std::vector<std::string> &items)
{
    std::string out;
    for (const std::string &it : items) {
        if (it.empty()) continue;
        if (!out.empty()) out += " ";
        bool has_space = it.find(' ') != std::string::npos ||
                         it.find('\t') != std::string::npos;
        if (has_space) out += "\"" + it + "\"";
        else out += it;
    }
    return out;
}

static bool make_parse_claspfile(const char *path, MakeConfig &cfg,
                                 std::string &err)
{
    FILE *f = fopen(path, "rb");
    if (!f) {
        err = std::string("cannot open ") + path;
        return false;
    }
    std::string section;
    std::string task_name;
    std::string line;
    char buf[4096];
    while (fgets(buf, sizeof buf, f)) {
        line = buf;
        while (!line.empty() && (line.back() == '\n' || line.back() == '\r')) line.pop_back();
        std::string t = make_trim(line);
        if (t.empty() || t[0] == '#' || (t.size() >= 2 && t[0] == '/' && t[1] == '/')) continue;
        if (t.front() == '[' && t.back() == ']') {
            std::string sec = make_trim(t.substr(1, t.size() - 2));
            if (sec == "project" || sec == "package") {
                section = "project";
                cfg.has_project = true;
            } else if (sec.compare(0, 5, "task ") == 0) {
                section = "task";
                task_name = make_trim(sec.substr(5));
                if (task_name.empty()) {
                    fclose(f);
                    err = "empty task name";
                    return false;
                }
            } else {
                fclose(f);
                err = "unknown section [" + sec + "]";
                return false;
            }
            continue;
        }
        size_t eq = t.find('=');
        if (eq == std::string::npos) {
            fclose(f);
            err = "expected key = value: " + t;
            return false;
        }
        std::string key = make_trim(t.substr(0, eq));
        std::string val = make_trim(t.substr(eq + 1));
        if (section == "project") {
            if (key == "name") cfg.name = make_unquote(val);
            else if (key == "entry") cfg.entry = make_unquote(val);
            else if (key == "output") cfg.output = make_unquote(val);
            else if (key == "link") cfg.link = val.find('[') != std::string::npos
                ? make_join_link(make_array(val)) : make_unquote(val);
            else if (key == "prebuild") cfg.prebuild = make_array(val);
            else if (key == "postbuild") cfg.postbuild = make_array(val);
            else {
                fclose(f);
                err = "unknown [project] key: " + key;
                return false;
            }
        } else if (section == "task") {
            if (key == "run") cfg.tasks[task_name] = make_unquote(val);
            else {
                fclose(f);
                err = "unknown task key: " + key;
                return false;
            }
        } else {
            fclose(f);
            err = "key outside a section: " + t;
            return false;
        }
    }
    fclose(f);
    return true;
}

static int make_shell(const std::string &cmd)
{
    if (cmd.empty()) return 0;
    fprintf(stderr, "clasp make: %s\n", cmd.c_str());
    int rc = system(cmd.c_str());
    if (rc != 0) fprintf(stderr, "clasp make: command failed (rc=%d)\n", rc);
    return rc;
}

static int make_run_task(const MakeConfig &cfg, const std::string &name)
{
    auto it = cfg.tasks.find(name);
    if (it == cfg.tasks.end()) {
        fprintf(stderr, "clasp make: unknown task '%s'\n", name.c_str());
        return 1;
    }
    return make_shell(it->second);
}

static int make_run_tasks(const MakeConfig &cfg,
                          const std::vector<std::string> &names)
{
    for (const std::string &name : names) {
        if (name.empty()) continue;
        auto it = cfg.tasks.find(name);
        if (it == cfg.tasks.end()) {
            fprintf(stderr, "clasp make: hook task '%s' is not defined\n", name.c_str());
            return 1;
        }
        int rc = make_shell(it->second);
        if (rc != 0) return rc;
    }
    return 0;
}

static int make_build_project(const MakeConfig &cfg, const std::string &prog)
{
    int rc = make_run_tasks(cfg, cfg.prebuild);
    if (rc != 0) return rc;

    std::string entry = cfg.entry.empty() ? "." : cfg.entry;
    std::string output = cfg.output;
    if (output.empty()) {
        if (cfg.name.empty()) {
            fprintf(stderr, "clasp make: [project] needs output or name\n");
            return 1;
        }
        output = cfg.name + ".exe";
    }
    std::filesystem::path op(output);
    if (op.has_parent_path()) {
        std::error_code ec;
        std::filesystem::create_directories(op.parent_path(), ec);
    }

    std::vector<std::string> args;
    args.push_back(prog);
    args.push_back(entry);
    args.push_back("-o");
    args.push_back(output);
    if (!cfg.link.empty()) {
        args.push_back("--link");
        args.push_back(cfg.link);
    }
    std::vector<char *> av;
    for (std::string &s : args) av.push_back((char *)s.c_str());
    rc = clasp_compile_main((int)av.size(), av.data());
    if (rc != 0) return rc;
    return make_run_tasks(cfg, cfg.postbuild);
}

static void make_usage(void)
{
    fprintf(stderr,
        "usage: clasp make [task] [--file Claspfile]\n"
        "  no task       build [project] (or run task 'build' when there is no entry)\n"
        "  build         build [project]\n"
        "  test / run    build, then run task 'test'/'run'\n"
        "  clean         run task 'clean', or remove output/package.ll\n"
        "  <task>        run a named [task] without building\n");
}

static int clasp_make_main(int argc, char **argv)
{
    std::string prog = argc > 0 ? argv[0] : "clasp.exe";
    std::string file = "Claspfile";
    std::string task = "build";
    for (int i = 2; i < argc; i++) {
        if (strcmp(argv[i], "--help") == 0 || strcmp(argv[i], "-h") == 0) {
            make_usage();
            return 0;
        } else if (strcmp(argv[i], "--file") == 0 && i + 1 < argc) {
            file = argv[++i];
        } else if (argv[i][0] == '-') {
            fprintf(stderr, "clasp make: unknown option %s\n", argv[i]);
            return 2;
        } else {
            task = argv[i];
        }
    }
    MakeConfig cfg;
    std::string err;
    if (!make_parse_claspfile(file.c_str(), cfg, err)) {
        fprintf(stderr, "clasp make: %s\n", err.c_str());
        return 2;
    }

    if (task == "clean") {
        auto it = cfg.tasks.find("clean");
        if (it != cfg.tasks.end()) return make_shell(it->second);
        if (!cfg.has_project) {
            fprintf(stderr, "clasp make: no clean task or [project]\n");
            return 1;
        }
        std::string entry = cfg.entry.empty() ? "." : cfg.entry;
        std::string output = cfg.output.empty() ? (cfg.name.empty() ? "" : cfg.name + ".exe") : cfg.output;
        std::error_code ec;
        if (!output.empty()) std::filesystem::remove(output, ec);
        std::filesystem::remove(std::filesystem::path(entry) / "package.ll", ec);
        printf("clasp make: cleaned\n");
        return 0;
    }

    if (!cfg.has_project) {
        auto it = cfg.tasks.find(task);
        if (it == cfg.tasks.end()) {
            if (task == "build") {
                fprintf(stderr, "clasp make: this Claspfile has no default build target; tasks:\n");
                for (const auto &kv : cfg.tasks)
                    fprintf(stderr, "  %s\n", kv.first.c_str());
                return 0;
            }
            fprintf(stderr, "clasp make: no [project] and no task '%s'\n", task.c_str());
            return 1;
        }
        return make_shell(it->second);
    }

    if (task == "build") return make_build_project(cfg, prog);
    if (task == "test" || task == "run") {
        int rc = make_build_project(cfg, prog);
        if (rc != 0) return rc;
        auto it = cfg.tasks.find(task);
        if (it != cfg.tasks.end()) return make_shell(it->second);
        if (task == "run") {
            std::string output = cfg.output.empty() ? cfg.name + ".exe" : cfg.output;
            return make_shell(output);
        }
        fprintf(stderr, "clasp make: [project] has no '%s' task\n", task.c_str());
        return 1;
    }
    return make_run_task(cfg, task);
}
