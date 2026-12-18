#include <stdio.h>
int main(void) {
    int a[5] = {1, 2, 3};
    char s[8] = {'a', 'b', 'c', 0};
    printf("%d %d %d %d %d %s %d\n",
           a[0], a[2], a[3], a[4], (int)sizeof(a), s, (int)s[3]);
    return 0;
}

