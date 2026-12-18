#include <stdio.h>
#include <stdint.h>

int main(void) {
    int neg = -1;
    uint32_t zero = 0;
    uint32_t one = 1;
    uint32_t two = 2;
    unsigned char uc = 255;
    uint16_t us = 65535;
    printf("%d %u %u %u %d %d\n",
           neg < (int)zero, neg, one - two, two - one,
           (int)(uc + 1), (int)(us + 1));
    printf("%d %u %u\n",
           neg < zero, neg < one, (uint32_t)neg);
    return 0;
}
