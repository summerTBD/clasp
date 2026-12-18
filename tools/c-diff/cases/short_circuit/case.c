#include <stdio.h>

int bump(int *p) {
    *p = *p + 1;
    return 1;
}

int main(void) {
    int n = 0;
    int a = 0 && bump(&n);
    int b = 1 || bump(&n);
    int c = 1 && bump(&n);
    int d = 0 || bump(&n);
    printf("%d %d %d %d %d\n", n, a, b, c, d);
    return 0;
}
