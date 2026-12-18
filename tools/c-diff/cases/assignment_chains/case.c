#include <stdio.h>
int main(void) {
    int a, b, c;
    a = b = c = 5;
    a += b = c = 3;
    printf("%d %d %d\n", a, b, c);
    return 0;
}
