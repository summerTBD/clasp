/* C99 6.5.7 bitwise shifts + 6.3.1.1 integer promotions */
#include <stdio.h>
#include <stdint.h>

int main(void) {
    unsigned char uc = 0x80;
    signed char sc = -16;
    uint16_t us = 0x8000;
    uint32_t u = 0x80000000u;
    int s = -16;
    printf("%d %d %d %d %d\n", uc >> 1, sc >> 2, us >> 1, u >> 31, s >> 2);
    printf("%d %d %u %d\n", uc << 1, sc << 1, u << 1, (int)(us << 1));
    return 0;
}
