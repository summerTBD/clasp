/* 共享的源码读取、包发现/import 合并与 clang 预处理。 */

/* 当前 package.ll 的输出流（由 06_main 打开，07_api/09_mlir_poc 写入）。 */
static FILE *out;

static char *read_entire(const char *path, long *out_sz)
{
    FILE *fp = fopen(path, "rb");
    if (!fp) die("cannot open %s", path);
    fseek(fp, 0, SEEK_END);
    long sz = ftell(fp);
    fseek(fp, 0, SEEK_SET);
    char *src = xmalloc((size_t)sz + 1);
    if (fread(src, 1, (size_t)sz, fp) != (size_t)sz) die("failed to read %s", path);
    fclose(fp);
    src[sz] = 0;
    if (out_sz) *out_sz = sz;
    return src;
}

/* #import:同一个包内只展开一次。
 * 我们的预处理是逐文件跑的,所以"只一次"必须在包这一层记账。 */
static std::vector<std::string> g_imported;

static char *rewrite_imports(const char *text, const char *dir)
{
    std::string out;
    std::string in(text);
    size_t p = 0;
    while (p < in.size()) {
        size_t e = in.find('\n', p);
        if (e == std::string::npos) e = in.size();
        std::string line = in.substr(p, e - p);
        size_t q = line.find_first_not_of(" \t");
        if (q != std::string::npos && line.compare(q, 7, "#import") == 0) {
            size_t a = line.find('"', q);
            size_t b = (a == std::string::npos) ? a : line.find('"', a + 1);
            if (a != std::string::npos && b != std::string::npos) {
                std::string target = line.substr(a + 1, b - a - 1);
                std::string key    = target;
                bool seen = false;
                for (size_t i = 0; i < g_imported.size(); i++)
                    if (g_imported[i] == key) { seen = true; break; }
                if (!seen) {
                    g_imported.push_back(key);
                    out += "#include \"" + target + "\"\n";
                }
                /* 已经导入过 —— 整行丢掉 */
                p = (e < in.size()) ? e + 1 : e;
                continue;
            }
        }
        out += line;
        if (e < in.size()) out += '\n';
        p = (e < in.size()) ? e + 1 : e;
    }
    (void)dir;
    return strdup(out.c_str());
}
static char *preprocess(const char *path);


static bool is_directory(const char *p)
{
    struct stat st;
    if (stat(p, &st) != 0) return false;
    return (st.st_mode & S_IFMT) == S_IFDIR;
}

/* 一个目录 = 一个 package:目录里所有 .clsp 编成一个单元,共用一个命名空间 */

/* 收集成员文件:被别的成员 #include 的不重复加入,main.clsp 排最前 */
static char **pkg_members(const char *dir, int *out_n)
{
    DIR *d = opendir(dir);
    if (!d) die("cannot open directory %s", dir);
    char **names = NULL;
    int    n = 0;
    struct dirent *e;
    while ((e = readdir(d)) != NULL) {
        size_t L = strlen(e->d_name);
        if (L <= 5 || strcmp(e->d_name + L - 5, ".clsp") != 0) continue;
        names = xrealloc(names, sizeof(char *) * (size_t)(n + 1));
        names[n++] = fmt("%s/%s", dir, e->d_name);
    }
    closedir(d);
    /* 被别的成员 #include 的文件不再作为成员加入,避免重复定义 */
    char **keep = NULL;
    int    nk = 0;
    for (int i = 0; i < n; i++) {
        char *txt = read_entire(names[i], NULL);
        bool  inc = false;
        for (int j = 0; j < n; j++) {
            if (i == j) continue;
            char *other = read_entire(names[j], NULL);
            const char *base = strrchr(names[i], '/');
            base = base ? base + 1 : names[i];
            if (strstr(other, base) && (strstr(other, "#include") || strstr(other, "#import"))) inc = true;
            free(other);
            if (inc) break;
        }
        free(txt);
        if (!inc) {
            keep = xrealloc(keep, sizeof(char *) * (size_t)(nk + 1));
            keep[nk++] = names[i];
        }
    }
    if (nk > 0) { names = keep; n = nk; }
    /* package 必须写在每个成员文件里 —— 否则编译单元就退回成 C 的文件模型 */
    for (int i = 0; i < n; i++) {
        char *txt = read_entire(names[i], NULL);
        if (!txt || !strstr(txt, "package ")) {
            const char *base = strrchr(names[i], '/');
            die("%s must start with 'package <name>;' -- every file belongs to a package",
                base ? base + 1 : names[i]);
        }
        free(txt);
    }
    if (n == 0) die("package %s contains no .clsp files", dir);
    std::sort(names, names + n, [](const char *a, const char *b) { return strcmp(a, b) < 0; });
    /* main.clsp 是固定入口:它的 package 就是整个包的包名,其它文件必须一致 */
    bool has_main = false;
    for (int i = 0; i < n; i++) {
        const char *b = strrchr(names[i], '/');
        b = b ? b + 1 : names[i];
        if (strcmp(b, "main.clsp") == 0) {
            char *tmp = names[0];
            names[0] = names[i];
            names[i] = tmp;
            has_main = true;
            break;
        }
    }
    if (!has_main) {
        die("package %s must have main.clsp as its fixed entry file", dir);
    }
    *out_n = n;
    return names;
}

/* ---- `import foo;`(跨包)----------------------------------------------
 * 纯文本展开:把 foo 的所有成员文件并进来,外面套 `namespace foo { }`。
 * 函数名因此变成 foo$bar,而 `foo.bar()` / `foo::bar()` 的查找已经支持命名空间。
 * 每个文件前插一条 #line,报错仍然指向真正的 .clsp。
 * v1 限制:类型/全局变量名不分命名空间;被导入的包里不能再 import。 */
static std::vector<std::string> g_import_dirs; /* 所有被 import 的包目录,给 -I 用 */

struct ImportEdge {
    std::string alias;   /* spelling in the importing file */
    std::string dir;     /* normalized package directory */
    std::string file;    /* normalized importing source file */
};

struct PkgState {
    int         state; /* 1 = collecting, 2 = emitted */
    std::string dir;
    std::string name;  /* declared package name = canonical namespace */
};

static std::map<std::string, PkgState> g_pkg_states;  /* key: normalized directory */
static std::map<std::string, std::string> g_pkg_name_dirs;
static std::string g_root_body;

static void add_import_dir(const std::string &d)
{
    for (size_t i = 0; i < g_import_dirs.size(); i++)
        if (g_import_dirs[i] == d) return;
    g_import_dirs.push_back(d);
}

static void add_import_namespace(const std::string &name)
{
    for (size_t i = 0; i < g_import_namespaces.size(); i++)
        if (g_import_namespaces[i] == name) return;
    g_import_namespaces.push_back(name);
}

static void add_import_binding(const std::string &file, const std::string &alias,
                               const std::string &target)
{
    for (size_t i = 0; i < g_import_bindings.size(); i++)
        if (g_import_bindings[i].file == file && g_import_bindings[i].alias == alias) {
            if (g_import_bindings[i].target != target)
                die("import alias '%s' refers to two different packages in %s",
                    alias.c_str(), file.c_str());
            return;
        }
    g_import_bindings.push_back(ImportBinding{file, alias, target});
}

static std::string path_dir(const char *p)
{
    std::string s(p);
    size_t k = s.find_last_of("/\\");
    return (k == std::string::npos) ? std::string(".") : s.substr(0, k);
}

static std::string find_import_dir(const std::string &name, const std::string &from)
{
    std::string c[4];
    c[0] = from + "/" + name;
    c[1] = from + "/../" + name;
    c[2] = "./" + name;
    c[3] = g_exe_dir + "/" + name;
    for (int i = 0; i < 4; i++)
        if (is_directory(c[i].c_str())) return c[i];
    return "";
}

static std::string normalize_dir(const std::string &p)
{
    std::error_code ec;
    std::filesystem::path q = std::filesystem::absolute(std::filesystem::path(p), ec);
    if (ec) q = std::filesystem::path(p);
    q = q.lexically_normal();
    return q.generic_string();
}

static bool is_import_ident(const std::string &s)
{
    if (s.empty()) return false;
    if (!(isalpha((unsigned char)s[0]) || s[0] == '_')) return false;
    for (size_t i = 1; i < s.size(); i++)
        if (!(isalnum((unsigned char)s[i]) || s[i] == '_')) return false;
    return true;
}

static std::string import_alias_from_path(const std::string &path)
{
    std::string s = path;
    while (!s.empty() && (s.back() == '/' || s.back() == '\\')) s.pop_back();
    size_t k = s.find_last_of("/\\");
    return (k == std::string::npos) ? s : s.substr(k + 1);
}

static std::string resolve_explicit_import(const std::string &path, const std::string &from)
{
    std::filesystem::path p(path);
    if (p.is_absolute()) return normalize_dir(path);
    return normalize_dir(from + "/" + path);
}

/* import foo;  |  import alias "relative/path";  |  import "relative/path"; */
static void parse_import_line(const std::string &line, size_t q, const std::string &here,
                              std::string &alias, std::string &idir)
{
    size_t i = q + 6;
    while (i < line.size() && (line[i] == ' ' || line[i] == '\t')) i++;
    if (i >= line.size() || line[i] == ';')
        die("import needs a package name or a quoted path");
    std::string path;
    if (line[i] == '"' || line[i] == '\'') {
        char quote = line[i++];
        size_t st = i;
        while (i < line.size() && line[i] != quote) i++;
        if (i >= line.size()) die("unterminated import path");
        path = line.substr(st, i - st);
        i++;
        alias = import_alias_from_path(path);
        idir = resolve_explicit_import(path, here);
    } else {
        size_t st = i;
        while (i < line.size() && (isalnum((unsigned char)line[i]) || line[i] == '_')) i++;
        std::string first = line.substr(st, i - st);
        if (first.empty()) die("expected a package name after import");
        size_t j = i;
        while (j < line.size() && (line[j] == ' ' || line[j] == '\t')) j++;
        if (j < line.size() && (line[j] == '"' || line[j] == '\'')) {
            char quote = line[j++];
            size_t st2 = j;
            while (j < line.size() && line[j] != quote) j++;
            if (j >= line.size()) die("unterminated import path");
            path = line.substr(st2, j - st2);
            alias = first;
            idir = resolve_explicit_import(path, here);
        } else {
            alias = first;
            path = first;
            idir = find_import_dir(first, here);
            if (idir.empty())
                die("import %s: no such package (looked next to %s)", first.c_str(), here.c_str());
        }
    }
    if (!is_import_ident(alias)) {
        if (!path.empty())
            die("cannot derive a valid import alias from path '%s'; write  import name \"path\";",
                path.c_str());
        die("import alias '%s' is not a valid identifier", alias.c_str());
    }
    idir = normalize_dir(idir);
    if (!is_directory(idir.c_str()))
        die("import %s: no such package directory '%s'", alias.c_str(), path.c_str());
}

/* Read one member file. Imports are not expanded here: they are recorded and
 * emitted as sibling namespace packages before the importing package, so a
 * package has one canonical namespace regardless of how many importers it has. */
static void merge_file(const char *path, bool strip_package, std::string &out,
                       std::vector<ImportEdge> *deps)
{
    char *raw = read_entire(path, NULL);
    if (!raw) die("cannot open %s", path);
    std::string s(raw);
    free(raw);

    std::string normpath;
    for (size_t i = 0; path[i]; i++) normpath += (path[i] == '\\' ? '/' : path[i]);
    out += "\n#line 1 \"" + normpath + "\"\n";

    std::string here = path_dir(path);
    size_t p = 0;
    while (p <= s.size()) {
        size_t e = s.find('\n', p);
        std::string line = s.substr(p, (e == std::string::npos ? s.size() : e) - p);
        size_t q = line.find_first_not_of(" \t\r");
        bool handled = false;
        if (q != std::string::npos) {
            if (strip_package && line.compare(q, 7, "package") == 0 &&
                line.size() > q + 7 && (line[q + 7] == ' ' || line[q + 7] == '\t')) {
                handled = true;                 /* imported bundle has its own package line */
            } else if (line.compare(q, 6, "import") == 0 &&
                       line.size() > q + 6 && (line[q + 6] == ' ' || line[q + 6] == '\t')) {
                std::string alias, idir;
                parse_import_line(line, q, here, alias, idir);
                deps->push_back(ImportEdge{alias, idir, import_path_key(normpath.c_str())});
                handled = true;
            }
        }
        /* keep a blank line for every removed package/import line so diagnostics
         * in the rest of this file keep their original line numbers */
        if (handled) out += "\n";
        else { out += line; out += '\n'; }
        if (e == std::string::npos) break;
        p = e + 1;
    }
}

static std::string read_package_name(const std::string &dir)
{
    int n = 0;
    char **names = pkg_members(dir.c_str(), &n);
    std::string found;
    for (int fi = 0; fi < n; fi++) {
        char *raw = read_entire(names[fi], NULL);
        if (!raw) die("cannot open %s", names[fi]);
        std::string s(raw);
        free(raw);
        size_t p = 0;
        while (p <= s.size()) {
            size_t e = s.find('\n', p);
            std::string line = s.substr(p, (e == std::string::npos ? s.size() : e) - p);
            size_t q = line.find_first_not_of(" \t\r");
            if (q != std::string::npos && line.compare(q, 7, "package") == 0 &&
                line.size() > q + 7 && (line[q + 7] == ' ' || line[q + 7] == '\t')) {
                size_t a = line.find_first_not_of(" \t", q + 7);
                size_t b = (a == std::string::npos) ? a : line.find_first_of(" \t\r;", a);
                if (a == std::string::npos || b == std::string::npos)
                    die("%s has an invalid package declaration", names[fi]);
                std::string pn = line.substr(a, b - a);
                if (found.empty()) found = pn;
                else if (found != pn)
                    die("file declares 'package %s;' but this package is '%s' (that name comes from another file in this package)",
                        pn.c_str(), found.c_str());
            }
            if (e == std::string::npos) break;
            p = e + 1;
        }
    }
    if (found.empty()) die("package directory %s has no package declaration", dir.c_str());
    return found;
}

static std::string collect_package(const std::string &dir, bool root, std::string &out)
{
    std::map<std::string, PkgState>::iterator it = g_pkg_states.find(dir);
    if (it != g_pkg_states.end()) {
        if (it->second.state == 1)
            die("import cycle involving package directory '%s'", dir.c_str());
        return it->second.name;
    }

    std::string canonical = read_package_name(dir);
    std::map<std::string, std::string>::iterator nd = g_pkg_name_dirs.find(canonical);
    if (nd != g_pkg_name_dirs.end() && nd->second != dir)
        die("package name '%s' is declared by two different directories ('%s' and '%s')",
            canonical.c_str(), nd->second.c_str(), dir.c_str());
    g_pkg_name_dirs[canonical] = dir;

    PkgState ps;
    ps.state = 1;
    ps.dir = dir;
    ps.name = canonical;
    g_pkg_states[dir] = ps;

    int n = 0;
    char **names = pkg_members(dir.c_str(), &n);
    std::string body;
    std::vector<ImportEdge> deps;
    for (int i = 0; i < n; i++)
        merge_file(names[i], !root, body, &deps);

    for (size_t i = 0; i < deps.size(); i++) add_import_dir(deps[i].dir);
    for (size_t i = 0; i < deps.size(); i++) {
        std::string target = collect_package(deps[i].dir, false, out);
        add_import_binding(deps[i].file, deps[i].alias, target);
    }

    if (root) {
        g_root_body = body;
    } else {
        /* import_ns allows struct definitions; all top-level declarations get
         * the declared package name as namespace prefix. Dependencies were
         * emitted above this block. */
        add_import_namespace(canonical);
        out += "import_ns " + canonical + " {\n";
        out += body;
        out += "}\n";
    }
    g_pkg_states[dir].state = 2;
    return canonical;
}

static char *load_package(const char *dir, bool no_pp)
{
    int n = 0;
    char **names = pkg_members(dir, &n);

    if (no_pp) {
        size_t total = 0;
        char **parts = xmalloc(sizeof(char *) * (size_t)n);
        for (int i = 0; i < n; i++) {
            parts[i] = read_entire(names[i], NULL);
            total += strlen(parts[i]);
        }
        char *all = xmalloc(total + 4096);
        all[0] = 0;
        for (int i = 0; i < n; i++) strcat(all, parts[i]);
        return all;
    }

    /* 整个翻译单元拼一次：依赖包先以独立 import_ns 块出现，根包最后。
     * 同一个包被多个地方 import 时只展开一次，避免重复定义。 */
    g_import_dirs.clear();
    g_pkg_states.clear();
    g_pkg_name_dirs.clear();
    g_root_body.clear();
    g_import_bindings.clear();
    g_import_namespaces.clear();
    std::string imported;
    collect_package(normalize_dir(dir), true, imported);
    std::string merged = imported + g_root_body;

    /* `#import "file"` 仍然按"只包含一次"改写(逐文件的那层) */
    char *fixed = rewrite_imports(merged.c_str(), dir);

    std::string imp = std::string(dir) + "/package.imp";
    FILE *ifp = fopen(imp.c_str(), "wb");
    if (!ifp) die("cannot write %s", imp.c_str());
    fwrite(fixed, 1, strlen(fixed), ifp);
    fclose(ifp);

    std::string tmp = std::string(dir) + "/package.i";
    std::string cmd = "clang --target=" + std::string(g_target_abi.triple) +
                      " -E -I\"" + std::string(dir) + "\" -I\"" + std::string(dir) +
                      "/..\" -I. -I\"" + g_exe_dir + "\"";
    for (size_t i = 0; i < g_import_dirs.size(); i++) cmd += " -I\"" + g_import_dirs[i] + "\"";
    cmd += " -x c \"" + imp + "\" -o \"" + tmp + "\"";
    if (system(cmd.c_str()) != 0) die("preprocessing failed (clang -E); clang must be on PATH");
    return read_entire(tmp.c_str(), NULL);
}

/* 预处理直接借 clang -E:宏、#include、条件编译全都免费拿到。
 * 我们的语法(# class / :: / ~T)对预处理器只是 token,不会被改动。 */
/* #import:同一个包内只展开一次。
 * 我们的预处理是逐文件跑的,所以"只一次"必须在包这一层记账。 */
static char *preprocess(const char *path)
{

    /* #import 改写后再预处理 */
    char *raw   = read_entire(path, NULL);
    char *fixed = rewrite_imports(raw, path);
    std::string imp = std::string(path) + ".imp";
    FILE *ifp = fopen(imp.c_str(), "wb");
    if (!ifp) die("cannot write %s", imp.c_str());
    fwrite(fixed, 1, strlen(fixed), ifp);
    fclose(ifp);
    std::string srcfile = imp;

    std::string tmp = imp + ".i";

    /* 允许 #include 相对源文件目录、当前目录、以及源码根(std/)解析 */
    std::string dir(path);

    size_t cut = dir.find_last_of("/\\");
    if (cut != std::string::npos && cut > 0) dir.resize(cut);
    std::string cmd = "clang --target=" + std::string(g_target_abi.triple) +
                      " -E -I\"" + dir + "\" -I\"" + dir + "/..\" -I. -I\"" +
                      g_exe_dir + "\" -x c \"" + srcfile + "\" -o \"" + tmp + "\"";
    if (system(cmd.c_str()) != 0) die("preprocessing failed (clang -E); clang must be on PATH");
    return read_entire(tmp.c_str(), NULL);
}
