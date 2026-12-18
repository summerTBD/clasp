#include <stdio.h>
struct S { int a[3]; int n; };
int main(void) {
    struct S s;
    s.a[0] = 1; s.a[1] = 2; s.a[2] = 3; s.n = 9;
    printf("%d %d %d %d %d\n",
           s.a[0], s.a[1], s.a[2], s.n, (int)sizeof(struct S));
    return 0;
}
