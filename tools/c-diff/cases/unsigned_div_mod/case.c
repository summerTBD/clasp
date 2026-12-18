#include <stdio.h>
#include <stdint.h>
int main(void) {
    uint32_t a = 0xFFFFFFFFu;
    printf("%u %u %u %u\n", a / 3, a % 3, a / 2, a % 2);
    return 0;
}
