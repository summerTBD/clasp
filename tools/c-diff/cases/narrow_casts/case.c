#include <stdio.h>
#include <stdint.h>

int main(void) {
    unsigned char uc = (unsigned char)300;
    uint16_t us = (uint16_t)-1;
    uint32_t u = (uint32_t)-1;
    int a = (int)uc;
    int b = (int)us;
    int c = (int)(uint16_t)u;
    printf("%u %u %d %d %u %d\n", (unsigned)uc, (unsigned)us, a, b, u, c);
    return 0;
}
