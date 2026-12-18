#include <stdio.h>
#include <stdint.h>

int main(void) {
    int x = 10;
    x += 5;
    x -= 3;
    x *= 2;
    x /= 4;
    x %= 4;
    x <<= 3;
    x >>= 1;
    x |= 5;
    x &= 13;
    x ^= 3;
    uint32_t u = 0x80000000u;
    u >>= 31;
    u <<= 1;
    printf("%d %u\n", x, u);
    return 0;
}
