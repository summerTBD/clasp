#include <stdio.h>
#include <stdint.h>

int main(void) {
    uint32_t u = 0x80000000u;
    int s = 0x40000000;
    printf("%u %u %d %u\n",
           u >> 31, u >> 1, s >> 1, u << 1);
    return 0;
}
