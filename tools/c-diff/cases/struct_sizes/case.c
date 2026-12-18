#include <stdio.h>
#include <stdint.h>

struct S {
    int a;
    char b;
    int c;
    uint16_t d;
};

int main(void) {
    struct S s;
    s.a = 1;
    s.b = 'x';
    s.c = 3;
    s.d = 40000;
    printf("%d %d %d %d %d %d\n",
           (int)sizeof(struct S), (int)sizeof(s), (int)sizeof(char),
           s.a, (int)s.b, (int)s.c);
    printf("%d %d %d\n", (int)s.d, (int)sizeof(int), (int)sizeof(uint16_t));
    return 0;
}
