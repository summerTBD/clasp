/* C99 6.5.2.1 array subscripting + 6.3.2.1 pointer conversions */
#include <stdio.h>

int main(void) {
    int a[2][3] = {{1, 2, 3}, {4, 5, 6}};
    int (*p)[3] = a;
    printf("%d %d %d %d\n", a[1][2], p[1][0], (int)sizeof(a), (int)sizeof(a[0]));
    return 0;
}
