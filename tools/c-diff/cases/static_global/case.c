#include <stdio.h>

int g = 0;
int sg = 5;

int next(void) {
    static int n = 0;
    n += 2;
    return n;
}

int main(void) {
    int a = next();
    int b = next();
    g = g + sg;
    printf("%d %d %d %d %d\n", a, b, g, sg, next());
    return 0;
}
