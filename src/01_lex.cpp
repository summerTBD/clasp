typedef enum { TK_EOF, TK_IDENT, TK_NUM, TK_STR, TK_PUNCT } TokKind;

typedef struct {
    TokKind     kind;
    char       *text;
    long long   ival;
    char       *str;
    int         slen;
    int         line;
    bool        is_rune;
    bool        bad_char;
} Token;

static std::vector<Token> toks;
static std::vector<const char *> tok_files;
static const char *g_lex_file;
static int ntok, captok;
static int    tok_i;

static void add_tok(Token t)
{
    if (ntok == captok) {
        captok = captok ? captok * 2 : 256;
        toks.resize((size_t)captok);
        tok_files.resize((size_t)captok);
        if (toks.empty() || tok_files.empty()) die("out of memory");
    }
    toks[ntok]      = t;
    tok_files[ntok] = g_lex_file;
    ntok++;
}

static void lex(const char *p, const char *fname)
{
    int line = 1;
    g_lex_file = fname;
    while (*p) {
        if (*p == '\n') { line++; p++; continue; }
        /* clang -E 的行标记:  # 12 "file"  */
        if (*p == '#') {
            const char *q = p + 1;
            while (*q == ' ' || *q == '\t') q++;
            if (*q >= '0' && *q <= '9') {
                int n = 0;
                while (*q >= '0' && *q <= '9') n = n * 10 + (*q++ - '0');
                while (*q == ' ' || *q == '\t') q++;
                if (*q == '"') {
                    const char *s = ++q;
                    while (*q && *q != '"') q++;
                    char *fn = xstrndup(s, (size_t)(q - s));
                    char *w  = fn;
                    for (char *r = fn; *r; r++) {
                        if (r[0] == '\\' && r[1] == '\\') r++;
                        *w++ = *r;
                    }
                    *w = 0;
                    g_lex_file = fn;
                }
                while (*p && *p != '\n') p++;
                if (*p == '\n') { p++; line = n; }
                continue;
            }
        }
        if (isspace((unsigned char)*p)) { p++; continue; }
        if (p[0] == '/' && p[1] == '/') { while (*p && *p != '\n') p++; continue; }
        if (p[0] == '/' && p[1] == '*') {
            p += 2;
            while (*p && !(p[0] == '*' && p[1] == '/')) { if (*p == '\n') line++; p++; }
            if (*p) p += 2;
            continue;
        }
        if (isdigit((unsigned char)*p)) {
            const char *s = p;
            int isf = 0;
            if (p[0] == '0' && (p[1] == 'x' || p[1] == 'X')) {
                p += 2;
                while (isxdigit((unsigned char)*p)) p++;
                Token h = {TK_NUM, xstrndup(s, (size_t)(p - s)), 0, NULL, 0, line};
                h.ival = (long long)strtoull(h.text, NULL, 0);
                add_tok(h);
                continue;
            }
            while (isdigit((unsigned char)*p)) p++;
            if (*p == '.') {
                isf = 1;
                p++;
                while (isdigit((unsigned char)*p)) p++;
            }
            if (*p == 'e' || *p == 'E') {
                isf = 1;
                p++;
                if (*p == '+' || *p == '-') p++;
                while (isdigit((unsigned char)*p)) p++;
            }
            if (isf && (*p == 'f' || *p == 'F')) p++;
            Token t = {TK_NUM, xstrndup(s, (size_t)(p - s)), 0, NULL, 0, line};
            t.ival = isf ? 0 : (long long)strtoull(t.text, NULL, 0);
            add_tok(t);
            continue;
        }
        if (isalpha((unsigned char)*p) || *p == '_') {
            const char *s = p;
            while (isalnum((unsigned char)*p) || *p == '_') p++;
            add_tok((Token){TK_IDENT, xstrndup(s, (size_t)(p - s)), 0, NULL, 0, line});
            continue;
        }
        if (*p == '\'') {
            const char *s0 = p;
            p++;
            int c = 0;
            bool is_rune = false;
            bool bad_char = false;
            if (p[0] == '\\' && p[1] == 'u' && p[2] == '{') {
                is_rune = true;
                p += 3;
                long long cp = 0;
                int digits = 0;
                bool ok = true;
                while (*p && *p != '}' && isxdigit((unsigned char)*p)) {
                    int d = (*p >= '0' && *p <= '9') ? (*p - '0')
                          : (*p >= 'a' && *p <= 'f') ? (*p - 'a' + 10)
                          : (*p - 'A' + 10);
                    cp = cp * 16 + d;
                    if (cp > 0x10FFFF) ok = false;
                    digits++;
                    p++;
                }
                if (*p == '}') p++; else ok = false;
                if (digits == 0 || cp > 0x10FFFF ||
                    (cp >= 0xD800 && cp <= 0xDFFF)) ok = false;
                if (*p == '\'') p++;
                Token t = {TK_NUM, xstrndup(s0, (size_t)(p - s0)), ok ? cp : -1,
                           NULL, 0, line};
                t.is_rune = true;
                add_tok(t);
                continue;
            }
            if (*p == '\\') {
                p++;
                if (*p >= '0' && *p <= '7') {
                    c = 0;
                    int digits = 0;
                    while (digits < 3 && *p >= '0' && *p <= '7') {
                        c = c * 8 + (*p - '0');
                        p++;
                        digits++;
                    }
                } else if (*p == 'x') {
                    p++;
                    c = 0;
                    while (isxdigit((unsigned char)*p)) {
                        int d = (*p >= '0' && *p <= '9') ? *p - '0'
                              : (*p >= 'a' && *p <= 'f') ? *p - 'a' + 10
                              : *p - 'A' + 10;
                        c = c * 16 + d;
                        p++;
                    }
                } else {
                    switch (*p) {
                    case 'n': c = '\n'; break;
                    case 't': c = '\t'; break;
                    case 'r': c = '\r'; break;
                    case 'a': c = '\a'; break;
                    case 'b': c = '\b'; break;
                    case 'f': c = '\f'; break;
                    case 'v': c = '\v'; break;
                    case '\\': c = '\\'; break;
                    case '\'': c = '\''; break;
                    default: c = *p; break;
                    }
                    p++;
                }
            } else {
                c = (unsigned char)*p++;
                if ((unsigned char)c >= 0x80) {
                    bad_char = true;
                    int extra = ((unsigned char)c >= 0xF0) ? 3
                              : ((unsigned char)c >= 0xE0) ? 2 : 1;
                    while (extra > 0 && *p && *p != '\'') { p++; extra--; }
                }
            }
            if (*p == '\'') p++;
            Token t = {TK_NUM, xstrndup(s0, (size_t)(p - s0)), c, NULL, 0, line};
            t.bad_char = bad_char;
            add_tok(t);
            continue;
        }
        if (*p == '"') {
            p++;
            char *buf = xmalloc(8192);
            int   n = 0;
            while (*p && *p != '"') {
                if (*p == '\\') {
                    p++;
                    if (*p >= '0' && *p <= '7') {
                        int v = 0;
                        int digits = 0;
                        while (digits < 3 && *p >= '0' && *p <= '7') {
                            v = v * 8 + (*p - '0');
                            p++;
                            digits++;
                        }
                        buf[n++] = (char)v;
                    } else if (*p == 'x') {
                        p++;
                        int v = 0;
                        while (isxdigit((unsigned char)*p)) {
                            int d = (*p >= '0' && *p <= '9') ? *p - '0'
                                  : (*p >= 'a' && *p <= 'f') ? *p - 'a' + 10
                                  : *p - 'A' + 10;
                            v = v * 16 + d;
                            p++;
                        }
                        buf[n++] = (char)v;
                    } else {
                        switch (*p) {
                        case 'n': buf[n++] = '\n'; break;
                        case 't': buf[n++] = '\t'; break;
                        case 'r': buf[n++] = '\r'; break;
                        case 'a': buf[n++] = '\a'; break;
                        case 'b': buf[n++] = '\b'; break;
                        case 'f': buf[n++] = '\f'; break;
                        case 'v': buf[n++] = '\v'; break;
                        case '\\': buf[n++] = '\\'; break;
                        case '"': buf[n++] = '"'; break;
                        default: buf[n++] = *p; break;
                        }
                        p++;
                    }
                } else {
                    if (*p == '\n') line++;
                    buf[n++] = *p++;
                }
            }
            if (*p == '"') p++;
            add_tok((Token){TK_STR, NULL, 0, buf, n, line});
            continue;
        }
        static const char *multi[] = {"<-", ":=", "<<=", ">>=", "->", "==", "!=", "<=", ">=", "&&", "||", "++", "--",
                                  "+=", "-=", "*=", "/=", "%=", "&=", "|=", "^=", "<<", ">>", "::", NULL};
        int matched = 0;
        for (int i = 0; multi[i]; i++) {
            size_t L = strlen(multi[i]);
            if (strncmp(p, multi[i], L) == 0) {
                add_tok((Token){TK_PUNCT, xstrndup(p, L), 0, NULL, 0, line});
                p += L;
                matched = 1;
                break;
