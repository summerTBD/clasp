#include <stdio.h>

int add(int a, int b) { return a + b; }
int mul(int a, int b) { return a * b; }

int apply(int (*f)(int, int), int a, int b) {
    return f(a, b);
}

int main(void) {
    int (*fp)(int, int) = add;
    printf("%d %d %d\n", fp(2, 3), apply(mul, 4, 5), apply(add, 10, 20));
    fp = mul;
    printf("%d %d\n", fp(6, 7), fp(8, 9));
    return 0;
}
