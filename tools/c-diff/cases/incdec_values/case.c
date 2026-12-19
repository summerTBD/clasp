/* C99 6.5.2.4 postfix ++/-- and 6.5.3.1 prefix ++/-- */
#include <stdio.h>

int main(void) {
    int i = 5;
    int a = i++;
    int b = ++i;
    int c = i--;
    int d = --i;
    printf("%d %d %d %d %d\n", i, a, b, c, d);

    int arr[3] = {10, 20, 30};
    int k = 0;
    arr[k++] = 7;
    printf("%d %d %d %d\n", arr[0], arr[1], arr[2], k);

    int *p = arr;
    int old = *p++;
    int next = *p;
    --p;
    printf("%d %d %d\n", old, next, *p);
    return 0;
}
