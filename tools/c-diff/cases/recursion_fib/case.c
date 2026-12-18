#include <stdio.h>
int fib(int n) { return n <= 1 ? n : fib(n - 1) + fib(n - 2); }
int main(void) {
    printf("%d %d %d\n", fib(0), fib(1), fib(10));
    return 0;
}
