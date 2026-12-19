/* C99 7.20.5 qsort with a function pointer callback */
#include <stdio.h>
#include <stdlib.h>

int cmp_asc(const void *a, const void *b) {
    int x = *(const int *)a;
    int y = *(const int *)b;
    return (x > y) - (x < y);
}

int main(void) {
    int a[6] = {5, 1, 4, 2, 6, 3};
    qsort(a, 6, sizeof(int), cmp_asc);
    printf("%d %d %d %d %d %d\n", a[0], a[1], a[2], a[3], a[4], a[5]);
    return 0;
}
