#include <stdio.h>
#include <stdint.h>

int main(void) {
    int neg = -1;
    uint32_t zero = 0;
    uint32_t umax = 4294967295u;
    int c = 1;
    uint32_t picked = (c ? neg : zero);
    uint32_t other = (c ? umax : zero);
    printf("%u %d %u %u\n", picked, picked == umax, other, (uint32_t)other);
    return 0;
}
