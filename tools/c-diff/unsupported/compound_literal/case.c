/* C99 6.5.2.5 compound literals */
#include <stdio.h>

struct P { int x; int y; };
int sum(struct P p) { return p.x + p.y; }

int main(void) {
    printf("%d %d\n", sum((struct P){.x = 2, .y = 3}),
           (int)sizeof((struct P){0}));
    return 0;
}
