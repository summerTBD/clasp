/* C99 6.7.3 type qualifiers: volatile */
#include <stdio.h>

int main(void) {
    volatile int x = 3;
    x = x + 4;
    int y = x;
    printf("%d %d\n", x, y);
    return 0;
}
