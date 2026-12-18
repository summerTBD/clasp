#include <stdio.h>
int main(void) {
    double a = 1.5, b = 2.25;
    printf("%.4f %.4f %.4f %d\n", a + b, a * b, b / a, a < b);
    return 0;
}
