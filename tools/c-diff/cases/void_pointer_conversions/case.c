/* C99 6.3.2.3 pointers: void * conversions */
#include <stdio.h>
#include <stddef.h>

void *identity(void *p) { return p; }

int take(void *p) { return *(int *)p; }

int main(void) {
    int x = 7;
    int *p = &x;
    void *v = p;
    int *q = v;
    int *r = (int *)identity(p);
    int *n = NULL;
    printf("%d %d %d %d %d\n", *q, *r, take(p), v == p, n == 0);
    v = NULL;
    printf("%d\n", v == NULL);
    return 0;
}
