#include <stdio.h>

int main(void) {
    float nanv = 0.0f / 0.0f;
    float infv = 1.0f / 0.0f;
    float nz = -0.0f;
    float seven = (float)7;
    printf("%d %d %d %d %d\n",
           nanv != nanv, nanv == nanv, infv > 1.0f, nz == 0.0f, seven == 7.0f);
    printf("%.4f %.4f\n",
           (double)(1 > 0 ? 1.25f : 0.5f), (double)seven);
    return 0;
}
