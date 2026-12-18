#include <stdio.h>
int g;
static int sg;
int main(void) {
    g += 2;
    sg += 3;
    printf("%d %d\n", g, sg);
    return 0;
}
