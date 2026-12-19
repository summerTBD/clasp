/* C99 6.7.8 initialization: designated struct members and zero initialization */
#include <stdio.h>

struct S { int a; int b; int c; };

int main(void) {
    struct S s = {.b = 7};
    printf("%d %d %d\n", s.a, s.b, s.c);
    return 0;
}
