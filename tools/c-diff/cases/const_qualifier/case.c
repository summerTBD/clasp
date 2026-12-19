/* C99 6.7.3 type qualifiers: const object and pointer to const */
#include <stdio.h>

int read_const(const int *p) { return *p; }

int main(void) {
    const int x = 7;
    const int *p = &x;
    int y = *p;
    printf("%d %d\n", x, y + read_const(p));
    return 0;
}
