/* C99 6.7.2.2 enumeration specifiers and 6.7.2.2p3 enumeration constants */
#include <stdio.h>

enum Color { RED, GREEN = 5, BLUE };
enum Flags { OFF = 1, ON = 2, FORCE = 8 };

int main(void) {
    enum Color c = BLUE;
    enum Flags f = ON;
    printf("%d %d %d %d %d\n", RED, GREEN, BLUE, (int)c, (int)f);
    return 0;
}
