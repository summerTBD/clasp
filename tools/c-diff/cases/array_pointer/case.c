#include <stdio.h>

int main(void) {
    int a[5] = {1, 2, 3, 4, 5};
    int *p = a;
    printf("%d %d %d %d %d\n",
           p[2], *(p + 4), a[0], (int)sizeof(a), (int)sizeof(p));
    return 0;
}
