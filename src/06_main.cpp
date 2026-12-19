static int clasp_compile_main(int argc, char **argv)
{
    const char *input = NULL;
    const char *output = NULL;
    bool        no_pp = false;
    const char *link_flags = "";
    const char *target_name = getenv("CLASP_TARGET");
    if (!target_name || !*target_name) {
#ifdef _WIN32
        target_name = "x86_64-pc-windows-msvc";
#else
        target_name = "x86_64-unknown-linux-gnu";
#endif
    }
    /* 编译器自带 std/ 的定位:argv[0] 的目录 */
    {
        std::string self = argv[0];
        size_t slash = self.find_last_of("/\\");
        g_exe_dir = (slash == std::string::npos) ? std::string(".") : self.substr(0, slash);
    }
    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "-o") == 0 && i + 1 < argc) output = argv[++i];
        else if (strcmp(argv[i], "--no-pp") == 0) no_pp = true;
        else if (strcmp(argv[i], "--link") == 0 && i + 1 < argc) link_flags = argv[++i];
        else if (strcmp(argv[i], "--target") == 0 && i + 1 < argc) target_name = argv[++i];
        else if (strncmp(argv[i], "--target=", 9) == 0) target_name = argv[i] + 9;
        else if (!input) input = argv[i];
    }
    if (!input) {
        fprintf(stderr, "usage: clasp <dir> [-o out.exe] [--target TRIPLE] [--no-pp] [--link FLAGS]\n"
                        "       clasp make [task] [--file Claspfile]\n");
        return 2;
    }
    select_target(target_name);

    g_file = input;
    /* ① 按 package 声明解析:扫当前目录下的子目录,找声明了这个包名的包 */
    if (!is_directory(input)) {
        std::error_code ec;
        for (auto& e : std::filesystem::directory_iterator(".", ec)) {
            if (!e.is_directory()) continue;
            for (auto& f : std::filesystem::directory_iterator(e.path(), ec)) {
                if (f.path().extension() != ".clsp") continue;
                char *txt = read_entire(f.path().string().c_str(), NULL);
                if (!txt) continue;
                std::string s(txt);
                size_t p = s.find("package");
                if (p != std::string::npos) {
                    size_t q = s.find_first_not_of(" \t\r\n", p + 7);
                    size_t r = q == std::string::npos ? q : s.find_first_of(" \t\r\n;", q);
                    if (r != std::string::npos && s.substr(q, r - q) == input) {
                        static std::string found = e.path().string();
                        input = found.c_str();
                    }
                }
            }
        }
        /* 当前目录自己也可能就是那个包 */
        if (!is_directory(input)) {
            for (auto& f : std::filesystem::directory_iterator(".", ec)) {
                if (f.path().extension() != ".clsp") continue;
                char *txt2 = read_entire(f.path().string().c_str(), NULL);
                if (!txt2) continue;
                std::string s2(txt2);
                size_t p2 = s2.find("package");
                if (p2 == std::string::npos) continue;
                size_t q2 = s2.find_first_not_of(" \t\r\n", p2 + 7);
                size_t r2 = q2 == std::string::npos ? q2 : s2.find_first_of(" \t\r\n;", q2);
                if (r2 != std::string::npos && s2.substr(q2, r2 - q2) == input) {
                    input = ".";
                    break;
                }
            }
        }
    }
    /* ② 路径形式:clasp mypkg 等价于 clasp ./mypkg */
    /* 包名解析:clasp mypkg 等价于 clasp ./mypkg(和 go build 一致) */
    if (!is_directory(input) && !strchr(input, '/') && !strchr(input, '\\')) {
        static char alt[1024];
        snprintf(alt, sizeof alt, "./%s", input);
        if (is_directory(alt)) input = alt;
    }
    register_builtin_types();
    bool is_pkg = is_directory(input);
    if (!is_pkg) {
        /* 编译单元是 package:单文件不能直接编,要编它所在的目录 */
        std::string dir(input);

        size_t cut = dir.find_last_of("/\\");
        if (cut != std::string::npos && cut > 0) dir.resize(cut);
        die("the compilation unit is a package, not a file -- compile the directory: clasp %s", dir.c_str());
    }
    char *src    = is_pkg ? load_package(input, no_pp)
                          : (no_pp ? read_entire(input, NULL) : preprocess(input));

    lex(src, input);
    parse_top();
    precheck_generics();
    validate_pure_functions();

    std::string ll;
    if (is_pkg) {
        std::string d(input);

        size_t L = d.size();
        while (L > 1 && (d[L - 1] == '/' || d[L - 1] == '\\')) d[--L] = 0;
        ll = d + "/package.ll";
    } else {
        ll = std::string(input) + ".ll";
    }
    out = fopen(ll.c_str(), "wb");
    if (!out) die("cannot write %s", ll.c_str());

    emit_program_api();      /* LLVM C++ API 后端 */

    fclose(out);

    /* main 的数量决定产物:1 个 -> exe,0 个 -> obj(库),多个 -> 报错 */
    int nmain = 0;
    for (Func *f = g_funcs; f; f = f->next)
        if (f->defined && strcmp(f->name, "main") == 0) nmain++;
    if (nmain > 1) die("package has %d main() definitions, at most one is allowed", nmain);

    /* 默认输出:与源文件同名的 .exe */
    std::string exebuf;
    if (!output) {
        /* 默认产物名 = 输入目录的末级名字。package 名可以不同于目录名。 */
        exebuf = input;
        {
            std::string t = exebuf;
            while (t.size() > 1 && (t.back() == '/' || t.back() == '\\')) t.pop_back();
            size_t s = t.find_last_of("/\\");
            if (s != std::string::npos) t = t.substr(s + 1);
            if (t.empty() || t == "." || t == "..") {
                char cwd[4096];
                if (getcwd(cwd, sizeof cwd)) {
                    t = cwd;
                    size_t q = t.find_last_of("/\\");
                    if (q != std::string::npos) t = t.substr(q + 1);
                }
            }
            std::string pp = input;
            while (pp.size() > 1 && (pp.back() == '/' || pp.back() == '\\')) pp.pop_back();
            size_t sl = pp.find_last_of("/\\");
            std::string parent = (sl == std::string::npos) ? "" : pp.substr(0, sl + 1);
            exebuf = parent + t;
        }
        size_t sep = exebuf.find_last_of("/\\");
        size_t dot = exebuf.find_last_of('.');
        if (dot != std::string::npos && (sep == std::string::npos || dot > sep)) exebuf.resize(dot);
        exebuf += ".exe";
        output = exebuf.c_str();
    }
    std::string cmd;
    /* 后端用的 clang 必须和链接的 LLVM 库同版本:新版打印的常量语法
     * (比如 f0x…)旧版 clang 解析不了。可以用 CLASP_CLANG 指定。 */
    const char *clang_bin = getenv("CLASP_CLANG");
    if (!clang_bin || !*clang_bin) clang_bin = "clang";
    if (nmain == 0) {
        /* 没有入口:这是一个库,只产出目标文件 */
        std::string obj = std::string(input) + ".obj";

        cmd = std::string(clang_bin) + " --target=" + g_target_abi.triple +
              " -c \"" + ll + "\" -o \"" + obj + "\" -Wno-override-module";
        fprintf(stderr, "clasp: no main() in this package -- compiled to %s (library)\n", obj.c_str());
        return system(cmd.c_str()) == 0 ? 0 : 1;
    }
    cmd = std::string(clang_bin) + " --target=" + g_target_abi.triple +
          " \"" + ll + "\" -o \"" + output + "\" -Wno-override-module " + std::string(link_flags);
    printf("%s\n", cmd.c_str());
    int rc = system(cmd.c_str());
    return rc == 0 ? 0 : 1;
}

int main(int argc, char **argv)
{
    if (argc >= 2 && strcmp(argv[1], "make") == 0) {
        return clasp_make_main(argc, argv);
    }
    return clasp_compile_main(argc, argv);
}
