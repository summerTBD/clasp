/* C99 6.10.3 variadic macros and __VA_ARGS__ */
#include <stdio.h>

#define CALL(f, ...) f(__VA_ARGS__)
#define FIRST(a, ...) (a)

int add3(int a, int b, int c) { return a + b + c; }

int main(void) {
    printf("%d %d\n", CALL(add3, 1, 2, 3), FIRST(7, 8, 9));
    return 0;
}
