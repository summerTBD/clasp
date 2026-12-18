#include <stdio.h>

int main(void) {
    float f1 = 1.9f;
    float f2 = -1.9f;
    double d = 3.99;
    printf("%d %d %d %.3f %.3f\n",
           (int)f1, (int)f2, (int)d, (double)(float)d, (double)(double)f1);
    return 0;
}
