/* C99 6.4.4.1 integer constants and suffixes */
#include <stdio.h>
#include <stdint.h>

int main(void) {
    uint32_t a = 0xFFFFFFFFu;
    int64_t b = 2147483648LL;
    uint64_t c = 18446744073709551615ULL;
    printf("%u %lld %llu\n", a, (long long)b, (unsigned long long)c);
    printf("%d %d %d\n", 077, 0x2a, 'A');
    return 0;
}
