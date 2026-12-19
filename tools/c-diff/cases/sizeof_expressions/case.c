/* C99 6.5.3.4 sizeof: arrays, members, expressions and conditional operands */
#include <stdio.h>

struct S { int a; char b[3]; };

int main(void) {
    int a[5];
    int i = 0;
    struct S s;
    printf("%d %d %d %d %d\n",
           (int)sizeof(a), (int)sizeof(a[0]), (int)sizeof(s),
           (int)sizeof(s.b), (int)sizeof(i++));
    printf("%d %d %d %d\n", i,
           (int)sizeof((char)1 + (char)2),
           (int)sizeof(1 ? (char)1 : (int)2),
           (int)sizeof(1 ? (short)1 : (char)2));
    return 0;
}
