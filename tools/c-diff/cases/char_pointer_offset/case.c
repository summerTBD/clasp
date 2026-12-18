#include <stdio.h>
int main(void) {
    char s[6] = {'a', 'b', 'c', 'd', 'e', 0};
    char *p = s;
    printf("%c %c %d\n", *p, *(p + 3), (int)((p + 4) - p));
    return 0;
}
