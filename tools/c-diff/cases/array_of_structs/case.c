#include <stdio.h>

struct P { int x; int y; };

int main(void) {
    struct P a[3];
    for (int i = 0; i < 3; i++) {
        a[i].x = i + 1;
        a[i].y = (i + 1) * 10;
    }
    int s = 0;
    for (int i = 0; i < 3; i++) s += a[i].x + a[i].y;
    printf("%d %d %d %d %d\n", a[0].x, a[1].y, a[2].x, a[2].y, s);
    return 0;
}
