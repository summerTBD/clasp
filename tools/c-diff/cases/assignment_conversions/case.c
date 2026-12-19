/* C99 6.5.16.1/6.5.16.2 assignment and compound assignment conversions */
#include <stdio.h>

int main(void) {
    int i = 7;
    unsigned u = 5;
    unsigned char b = 250;
    double d = 5.0;
    i /= 2.0;
    u -= 10;
    b += 10;
    d /= 2;
    printf("%d %u %u %.2f\n", i, u, (unsigned)b, d);
    return 0;
}
