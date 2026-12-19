/* C99 6.7.8 struct assignment copies pointer fields */
#include <stdio.h>

struct Box { int val; int *p; };

int main(void) {
    int x = 5;
    struct Box b;
    b.val = 3;
    b.p = &x;
    struct Box c = b;
    *c.p = 9;
    printf("%d %d %d\n", c.val, b.val, x);
    return 0;
}
