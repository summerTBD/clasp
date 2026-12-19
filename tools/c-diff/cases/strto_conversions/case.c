/* C99 7.20.1 numeric conversions: strtol, strtoul, strtod */
#include <stdio.h>
#include <stdlib.h>

int main(void) {
    char *end = 0;
    long a = strtol("  -42xyz", &end, 10);
    printf("%ld %s\n", a, end);
    unsigned long b = strtoul("0xFFtail", &end, 0);
    printf("%lu %s\n", b, end);
    double d = strtod("1.5e2!", &end);
    printf("%.1f %s\n", d, end);
    printf("%ld %lu %ld\n",
           strtol("077", &end, 0),
           strtoul("1010", &end, 2),
           strtol("-0", &end, 10));
    return 0;
}
