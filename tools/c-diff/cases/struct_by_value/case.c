#include <stdio.h>
struct Pair { int x; int y; };
struct Pair addp(struct Pair a, struct Pair b) {
    struct Pair r;
    r.x = a.x + b.x;
    r.y = a.y + b.y;
    return r;
}
int main(void) {
    struct Pair a = {.x = 2, .y = 3};
    struct Pair b = {.x = 4, .y = 5};
    struct Pair r = addp(a, b);
    printf("%d %d\n", r.x, r.y);
    return 0;
}
