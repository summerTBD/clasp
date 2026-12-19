/* C99 7.19.6.6 snprintf; Windows UCRT link path does not provide sprintf here */
#include <stdio.h>

int main(void) {
    char a[64];
    char b[8];
    int n = snprintf(a, sizeof(a), "%d:%s:%.2f", 42, "x", 3.5);
    int m = snprintf(b, 5, "abcdef");
    printf("%d %s %d %s\n", n, a, m, b);
    return 0;
}
