#include <stdio.h>
int main(void) {
    int i = 0;
    printf("%d %d\n", (int)sizeof(i++), i);
    return 0;
}
