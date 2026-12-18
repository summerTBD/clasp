#include <stdio.h>
#include <stdint.h>
int main(void) {
    uint32_t a = 0xFFFFFFFFu, b = 2;
    printf("%u %u %u\n", a + b, a * b, a / 3);
    return 0;
}
