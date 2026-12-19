/* C99 6.7.8 union initialization */
#include <stdio.h>

union U { int i; unsigned char b[4]; };

int main(void) {
    union U u = {.i = 0x01020304};
    printf("%d %d %d\n", u.i, (int)u.b[0], (int)u.b[3]);
    return 0;
}
