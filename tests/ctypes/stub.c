#include <stdbool.h>
#include <stddef.h>

struct Probe {
    char c;
    short s;
    int i;
    long l;
    long long ll;
    size_t z;
    _Bool b;
};

long long ctype_scalars(char c, short s, int i, long l, long long ll,
                        size_t z, _Bool b, float f, double d)
{
    if (c != 7 || s != -1234 || i != -123456 || l != -765432) return 0;
    if (ll != 1234567890123LL || z != 4000000000ULL) return 0;
    if (b != 1 || f != 1.5f || d != 2.25) return 0;
    return 77;
}

int ctype_probe(struct Probe p)
{
    if (p.c != 7 || p.s != -1234 || p.i != -123456) return 0;
    if (p.l != -765432 || p.ll != 1234567890123LL) return 0;
    if (p.z != 4000000000ULL || p.b != 1) return 0;
    return 42;
}
