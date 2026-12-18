#include <stdio.h>

int main(void) {
    int a = -7;
    int b = 2;
    printf("%d %d %d %d %d %d\n",
           a / b, a % b, 7 / -2, 7 % -2, -7 / -2, -7 % -2);
    return 0;
}
