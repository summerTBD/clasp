#include <stdio.h>
#include <stdint.h>

int main(void) {
    uint32_t a = 0xF0F0F0F0u;
    uint32_t b = 0x0F0F0F0Fu;
    int s = -16;
    printf("%u %u %u %d %d\n",
           a & b, a | b, a ^ b, ~s, s >> 2);
    printf("%u %d %d\n", a << 4, s & 15, (int)(a >> 28));
    return 0;
}
