/* C99 6.7.7 type definitions */
#include <stdio.h>

typedef int MyInt;
typedef MyInt *MyIntPtr;

int main(void) {
    MyInt x = 4;
    MyIntPtr p = &x;
    printf("%d %d\n", x, *p);
    return 0;
}
