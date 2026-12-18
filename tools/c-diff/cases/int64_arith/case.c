#include <stdio.h>
#include <stdint.h>
int main(void) {
    int64_t a = 9000000000000LL, b = 7;
    printf("%lld %lld %lld %lld %lld\n", (long long)(a / b), (long long)(a % b),
           (long long)(-a / b), (long long)(-a % b),
           (long long)(1000000LL * 1000000LL));
    return 0;
}
