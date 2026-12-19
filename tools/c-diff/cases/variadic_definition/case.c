/* C99 5.2.4.1 / 6.7.5.3 variadic function definition */
#include <stdio.h>

int first(int n, ...) { return n; }

int main(void) {
    printf("%d\n", first(3, 1, 2, 3));
    return 0;
}
