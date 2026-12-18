#include <stdio.h>
int main(void) {
    unsigned char c = 0x80;
    int a = ~c;
    int b = c << 1;
    printf("%d %d %d\n", a, b, c >> 1);
    return 0;
}
