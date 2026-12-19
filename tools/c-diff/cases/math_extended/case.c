/* C99 7.12.7/7.12.9/7.12.10/7.12.12 math functions */
#include <stdio.h>
#include <math.h>

int main(void) {
    printf("%.4f %.4f %.4f %.4f %.4f\n",
           pow(2.0, 3.0), floor(-1.2), ceil(-1.2),
           fmod(7.5, 2.0), fabs(-4.25));
    return 0;
}
