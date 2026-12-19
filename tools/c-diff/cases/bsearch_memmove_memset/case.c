/* C99 7.20.5 bsearch and 7.21.2/7.21.4 memory and comparison functions */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

int cmp_asc(const void *a, const void *b) {
    int x = *(const int *)a;
    int y = *(const int *)b;
    return (x > y) - (x < y);
}

int main(void) {
    int a[5] = {1, 3, 5, 7, 9};
    int key = 7;
    int *p = (int *)bsearch(&key, a, 5, sizeof(int), cmp_asc);
    printf("%d %d\n", *p, (int)(p - a));

    char buf[8];
    memset(buf, 'x', 5);
    buf[5] = 0;
    printf("%s\n", buf);

    int dst[5] = {1, 2, 3, 4, 5};
    memmove(dst + 1, dst, 4 * sizeof(int));
    printf("%d %d %d %d %d\n", dst[0], dst[1], dst[2], dst[3], dst[4]);

    char s1[8] = {'a', 'b', 'c', 0};
    char s2[8] = {'a', 'b', 'd', 0};
    printf("%d %d\n", memcmp(s1, s2, 3) < 0, memcmp(s1, s2, 2) == 0);
    return 0;
}
