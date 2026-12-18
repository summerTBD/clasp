#include <stdio.h>
int main(void) {
    double d = 1.0 / 3.0;
    float f = (float)d;
    double back = (double)f;
    printf("%.6f %d\n", back, back == d);
    return 0;
}
