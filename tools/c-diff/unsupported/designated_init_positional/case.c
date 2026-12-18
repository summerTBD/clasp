#include <stdio.h>

struct P { int x; int y; };

int main(void) {
    struct P p = {.y = 4, .x = 3};
    struct P q = {7};
    struct P r = {0};
    printf("%d %d %d %d %d %d\n", p.x, p.y, q.x, q.y, r.x, r.y);
    return 0;
}
