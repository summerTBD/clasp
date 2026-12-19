/* C99 6.4.4.4 character escape sequences: hex and octal */
#include <stdio.h>

int main(void) {
    char a[4] = {'\x41', '\x42', '\x43', 0};
    char b[4] = {'\101', '\102', '\103', 0};
    printf("%s %s %d\n", a, b, (int)a[1]);
    return 0;
}
