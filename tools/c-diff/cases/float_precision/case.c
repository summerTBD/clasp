#include <stdio.h>
int main(void) {
    float f = 1.0f / 3.0f;
    double d = (double)f;
    printf("%.6f %.6f %d\n", (double)f, d, (float)d == f);
    return 0;
}
