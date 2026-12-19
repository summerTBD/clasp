/* C99 6.5.2.1 multidimensional array subscripting */
#include <stdio.h>

int main(void) {
    int a[2][3];
    a[0][0] = 1;
    a[1][2] = 6;
    printf("%d %d %d\n", a[1][2], (int)sizeof(a), (int)sizeof(a[0]));
    return 0;
}
