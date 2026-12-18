#include <stdio.h>
int main(void) {
    int x = 2;
    printf("%d %d\n", x == 1 ? 10 : x == 2 ? 20 : 30, x == 3 ? 1 : 0);
    return 0;
}
