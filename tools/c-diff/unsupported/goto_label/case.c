/* C99 6.8.6 goto and labeled statements */
#include <stdio.h>

int main(void) {
    int i = 0;
loop:
    i = i + 1;
    if (i < 3) goto loop;
    printf("%d\n", i);
    return 0;
}
