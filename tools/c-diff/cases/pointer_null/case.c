#include <stdio.h>
int main(void) {
    int *p = 0;
    int x = 5;
    int *q = &x;
    printf("%d %d %d\n", p == 0, q != 0, *q);
    return 0;
}
