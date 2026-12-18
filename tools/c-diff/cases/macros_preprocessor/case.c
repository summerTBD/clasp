#include <stdio.h>
#define N 5
#define ADD(a, b) ((a) + (b))
int main(void) {
    printf("%d %d %d\n", N, ADD(3, 4), ADD(10, 20) * 2);
    return 0;
}
