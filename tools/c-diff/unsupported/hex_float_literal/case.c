/* C99 6.4.4.2 hexadecimal floating constants */
#include <stdio.h>

int main(void) {
    double a = 0x1.8p1;
    float b = 0x1p-2f;
    printf("%.4f %.4f\n", a, (double)b);
    return 0;
}
