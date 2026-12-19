/* C99 6.10.1 conditional inclusion / 6.10.3 macro replacement */
#include <stdio.h>
#define FLAG 1
#if FLAG
#define PICK 11
#else
#define PICK 22
#endif
#undef FLAG
#ifdef FLAG
#define AFTER 33
#else
#define AFTER 44
#endif
int main(void) {
    printf("%d %d\n", PICK, AFTER);
    return 0;
}
