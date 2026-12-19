/* C99 6.10.3.2 # stringification and 6.10.3.3 ## token pasting */
#include <stdio.h>

#define STR(x) #x
#define CAT(a, b) a##b
#define XCAT(a, b) CAT(a, b)
#define MAKE(n) var##n

int main(void) {
    int var1 = 7;
    int xy = 9;
    printf("%s %d %d\n", STR(hello), MAKE(1), xy);
    printf("%d\n", XCAT(1, 2) + CAT(3, 4));
    return 0;
}
