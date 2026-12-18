#include <stdio.h>

struct Inner { int a; int b; };
struct Outer { struct Inner in; int c; };
union U { int i; unsigned char b[4]; };

int main(void) {
    struct Outer o;
    o.in.a = 1;
    o.in.b = 2;
    o.c = 3;
    union U u;
    u.i = 0x01020304;
    printf("%d %d %d %d %d\n",
           o.in.a, o.in.b, o.c, (int)sizeof(struct Outer), (int)sizeof(union U));
    printf("%d %d %d %d\n", (int)u.b[0], (int)u.b[1], (int)u.b[2], (int)u.b[3]);
    return 0;
}
