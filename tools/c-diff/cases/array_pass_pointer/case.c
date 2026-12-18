#include <stdio.h>
void fill(int *a, int n) {
    for (int i = 0; i < n; i++) a[i] = i * i;
}
int main(void) {
    int a[5];
    fill(a, 5);
    int s = 0;
    for (int i = 0; i < 5; i++) s += a[i];
    printf("%d %d\n", a[3], s);
    return 0;
}
