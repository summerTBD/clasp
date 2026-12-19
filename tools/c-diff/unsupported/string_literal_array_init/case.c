/* C99 6.7.8 string literal initializes a char array */
#include <stdio.h>

int main(void) {
    char s[8] = "abc";
    printf("%s %d\n", s, (int)sizeof(s));
    return 0;
}
