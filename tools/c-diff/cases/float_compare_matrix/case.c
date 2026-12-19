/* C99 6.5.8/6.5.9 equality and relational operators on floating values */
#include <stdio.h>

int main(void) {
    float nanv = 0.0f / 0.0f;
    float infv = 1.0f / 0.0f;
    float nz = -0.0f;
    float one = 1.0f;
    printf("%d %d %d %d %d %d\n",
           nanv < one, nanv <= one, nanv > one, nanv >= one,
           nanv == nanv, nanv != nanv);
    printf("%d %d %d %d %d %d\n",
           one < infv, one <= infv, infv > one, infv >= one,
           nz == 0.0f, nz < 0.0f);
    return 0;
}
