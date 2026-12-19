/* C99 6.3.1.8 usual arithmetic conversions */
#include <stdio.h>
#include <stdint.h>

int main(void) {
    int s = -1;
    unsigned u = 0;
    int64_t s64 = -2;
    uint64_t u64 = 1;
    uint32_t u32 = 0xFFFFFFFFu;
    printf("%d %d %d %d %d %d\n",
           s < u, s64 < u64, s64 < u32, s < u64, u32 > s64, s64 < u);
    printf("%llu %llu %llu %llu\n",
           (unsigned long long)(s + u64),
           (unsigned long long)(s64 + u64),
           (unsigned long long)(u32 + s64),
           (unsigned long long)(s + u));
    return 0;
}
