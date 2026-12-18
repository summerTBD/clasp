#include <stdio.h>
#include <stdint.h>
int main(void) {
    uint32_t u = 10;
    int s = -3;
    printf("%u %u %d %d\n", u * s, u + s, s > u, (int)(s < u));
    return 0;
}
