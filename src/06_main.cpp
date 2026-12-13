int main(int argc, char **argv)
{
    const char *input = NULL;
    const char *output = NULL;
    bool        no_pp = false;
    const char *link_flags = "";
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
        else if (!input) input = argv[i];
    }
    if (!input) {
        fprintf(stderr, "usage: clasp <dir> [-o out.exe] [--no-pp] [--link FLAGS]\n");
        return 2;
    }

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

    fprintf(out, "target triple = \"x86_64-pc-windows-msvc\"\n\n");
    for (size_t i = 0; i < g_classes.size(); i++) {
        Type *t = g_classes[i];
        if (t->fields.size() == 0) {
            fprintf(out, "%%%s = type { i8 }\n", t->name);
            continue;
        }
        fprintf(out, "%%%s = type { ", t->name);
        for (int k = 0; k < t->fields.size(); k++)
            fprintf(out, "%s%s", k ? ", " : "", ir_type(t->fields[k].ty));
        fprintf(out, " }\n");
    }
    fprintf(out, "\n");
    /* 字符串常量:[len+1 x i8],末尾补 0 */
    for (size_t i = 0; i < g_global_defs.size(); i++) {
        if (g_global_defs[i].ty->kind == TY_ARRAY) {
            /* 数组全局:[N x T] [T v0, T v1, ...] —— 没写到的元素补 0 */
            long long len = g_global_defs[i].ty->alen;
            Type *el     = g_global_defs[i].ty->base;
            std::string iv;
            for (long long k = 0; k < len; k++) {
                long long v = (size_t)k < g_global_defs[i].init_list.size()
                                  ? g_global_defs[i].init_list[(size_t)k] : 0;
                if (k) iv += ", ";
                iv += ir_type(el);
                iv += " ";
                iv += std::to_string(v);
            }
            fprintf(out, "@%s = %s global %s [%s]\n", g_global_defs[i].name,
                    g_global_defs[i].is_public ? "external" : "internal",
                    ir_type(g_global_defs[i].ty), iv.c_str());
        } else if (g_global_defs[i].ty->kind == TY_STRUCT) {
            fprintf(out, "@%s = %s global %s zeroinitializer\n", g_global_defs[i].name,
                    g_global_defs[i].is_public ? "external" : "internal",
                    ir_type(g_global_defs[i].ty));
        } else {
            fprintf(out, "@%s = %s global %s %lld\n", g_global_defs[i].name,
                    g_global_defs[i].is_public ? "external" : "internal",
                    ir_type(g_global_defs[i].ty), g_global_defs[i].init);
        }
    }
    for (size_t i = 0; i < g_statics.size(); i++) {
        fprintf(out, "%s = internal global %s %lld\n", g_statics[i].name,
                ir_type(g_statics[i].ty), g_statics[i].init);
    }
    for (size_t i = 0; i < g_strlits.size(); i++) {
        fprintf(out, "%s = private constant [%d x i8] c\"", g_strlits[i].name,
                g_strlits[i].len + 1);
        for (int k = 0; k < g_strlits[i].len; k++) {
            unsigned char c = (unsigned char)g_strlits[i].bytes[k];
            if (c >= 32 && c < 127 && c != '"' && c != '\\') fputc(c, out);
            else fprintf(out, "\\%02X", c);
        }
        fprintf(out, "\\00\"\n");
    }
    fprintf(out, "\n");
    /* vtable + as 函数 */
    for (ImplGen *g = g_impls; g; g = g->next) {
        Type *it = find_class(g->iface);
        if (!it) continue;
        fprintf(out, "@%s = private constant [%d x ptr] [", g->vtbl_name, it->imeths.size());
        for (int i = 0; i < it->imeths.size(); i++) {
            char *fn = sym3(g->type, g->iface, it->imeths[i].name);
            if (!find_func(fn)) die("impl %s for %s is missing method %s", g->iface, g->type, it->imeths[i].name);
            fprintf(out, "%sptr @%s", i ? ", " : "", fn);
        }
        fprintf(out, "]\n");
    fprintf(out, "define %%%s @%s(ptr %%p) {\n", g->iface, fmt("%s_as_%s", g->type, g->iface));
        fprintf(out, "  %%s0 = insertvalue %%%s poison, ptr %%p, 0\n", g->iface);
        fprintf(out, "  %%vt = getelementptr [%d x ptr], ptr @%s, i64 0, i64 0\n", it->imeths.size(),
                g->vtbl_name);
        fprintf(out, "  %%s1 = insertvalue %%%s %%s0, ptr %%vt, 1\n", g->iface);
        fprintf(out, "  ret %%%s %%s1\n}\n", g->iface);
    }
    fprintf(out, "\n");

    for (Func *f = g_funcs; f; f = f->next) emit_func(f);

    fclose(out);

    /* main 的数量决定产物:1 个 -> exe,0 个 -> obj(库),多个 -> 报错 */
    int nmain = 0;
    for (Func *f = g_funcs; f; f = f->next)
        if (f->defined && strcmp(f->name, "main") == 0) nmain++;
    if (nmain > 1) die("package has %d main() definitions, at most one is allowed", nmain);

    /* 默认输出:与源文件同名的 .exe */
    std::string exebuf;
    if (!output) {
        /* 默认产物名 = 包名(目录名),不是输入的路径 */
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
            exebuf = parent + (g_pkg_name ? std::string(g_pkg_name) : t);
        }
        size_t sep = exebuf.find_last_of("/\\");
        size_t dot = exebuf.find_last_of('.');
        if (dot != std::string::npos && (sep == std::string::npos || dot > sep)) exebuf.resize(dot);
        exebuf += ".exe";
        output = exebuf.c_str();
    }
    std::string cmd;
    if (nmain == 0) {
        /* 没有入口:这是一个库,只产出目标文件 */
        std::string obj = std::string(input) + ".obj";

        cmd = "clang -c \"" + ll + "\" -o \"" + obj + "\" -Wno-override-module";
        fprintf(stderr, "clasp: no main() in this package -- compiled to %s (library)\n", obj.c_str());
        return system(cmd.c_str()) == 0 ? 0 : 1;
    }
    cmd = "clang \"" + ll + "\" -o \"" + output + "\" -Wno-override-module " + std::string(link_flags);
    printf("%s\n", cmd.c_str());
    int rc = system(cmd.c_str());
    return rc == 0 ? 0 : 1;
}
