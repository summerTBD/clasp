/* C99 7.20.3 memory management functions */
#include <stdio.h>
#include <stdlib.h>

int main(void) {
    int *p = malloc(sizeof(int) * 5);
    for (int i = 0; i < 5; i++) p[i] = i * i;
    p = realloc(p, sizeof(int) * 8);
    for (int i = 5; i < 8; i++) p[i] = i * i;
    int s = 0;
    for (int i = 0; i < 8; i++) s += p[i];
    printf("%d %d %d\n", p[0], p[7], s);
    free(p);
    return 0;
}
