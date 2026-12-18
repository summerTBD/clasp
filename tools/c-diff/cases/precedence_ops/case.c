#include <stdio.h>
int main(void) {
    int a = 2, b = 3, c = 4;
    printf("%d %d %d %d\n", a + b * c, a << b & 7, a < b && b < c, a | b & c);
    return 0;
}
