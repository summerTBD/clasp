#include <stdio.h>

int main(void) {
    int a[8];
    for (int i = 0; i < 8; i++) a[i] = i * 3;
    int *p = &a[1];
    int *q = &a[6];
    printf("%d %d %d %d %d\n",
           (int)(q - p), (int)(p - q), p < q, p == q, q[-1]);
    return 0;
}
