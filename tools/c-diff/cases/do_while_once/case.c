#include <stdio.h>
int main(void) {
    int n = 0;
    do { n += 1; } while (n < 0);
    printf("%d\n", n);
    return 0;
}
