#include <stdio.h>

struct P { int x; int y; };

int main(void) {
    struct P p = {.y = 4, .x = 3};
    printf("%d %d\n", p.x, p.y);
    return 0;
}
