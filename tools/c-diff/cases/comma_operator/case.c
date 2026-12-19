/* C99 6.5.17 comma operator */
#include <stdio.h>

int main(void) {
    int x = 0, y = 0;
    int z = (x = 1, y = 2, x + y);
    int w = 0;
    w = (x += 3, y += 4, x * y);
    printf("%d %d %d %d\n", x, y, z, w);
    return 0;
}
