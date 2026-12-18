#include <stdio.h>
int main(void) {
    int a = 0, b = -5, c = 2;
    printf("%d %d %d %d\n", !a, !b, a || b, b && c);
    return 0;
}
