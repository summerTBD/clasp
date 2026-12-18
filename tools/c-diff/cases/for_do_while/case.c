#include <stdio.h>

int main(void) {
    int s = 0;
    for (int i = 0; i < 5; i++) {
        if (i == 3) continue;
        s += i;
    }
    int j = 0;
    do {
        j++;
    } while (j < 3);
    int k = 0;
    int t = 0;
    while (k < 6) {
        k++;
        if (k == 2) continue;
        if (k == 5) break;
        t += k;
    }
    printf("%d %d %d\n", s, j, t);
    return 0;
}
