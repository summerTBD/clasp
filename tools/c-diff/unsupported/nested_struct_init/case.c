/* C99 6.7.8 nested struct initialization with designators */
#include <stdio.h>

struct I { int x; int y; };
struct O { struct I in; int z; };

int main(void) {
    struct O o = {.in = {.x = 1, .y = 2}, .z = 3};
    printf("%d %d %d\n", o.in.x, o.in.y, o.z);
    return 0;
}
