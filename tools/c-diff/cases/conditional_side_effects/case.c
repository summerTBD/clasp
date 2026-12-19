/* C99 6.5.15 conditional operator: only one branch is evaluated */
#include <stdio.h>

int bump(int *p) {
    *p = *p + 1;
    return 1;
}

int main(void) {
    int n = 0;
    int a = 1 ? bump(&n) : bump(&n);
    int b = 0 ? bump(&n) : 20;
    int c = (n > 0) ? 5 : 7;
    int d = 0 ? 11 : bump(&n);
    printf("%d %d %d %d %d\n", n, a, b, c, d);
    return 0;
}
