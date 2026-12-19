/* C99 6.7.8 designators for array elements */
#include <stdio.h>

int main(void) {
    int a[5] = {[2] = 7, [4] = 9};
    printf("%d %d %d %d %d\n", a[0], a[1], a[2], a[3], a[4]);
    return 0;
}
