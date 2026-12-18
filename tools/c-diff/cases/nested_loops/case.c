#include <stdio.h>
int main(void) {
    int sum = 0, count = 0;
    for (int i = 0; i < 4; i++) {
        for (int j = 0; j < 4; j++) {
            if (j == 1) continue;
            if (i == 2 && j == 2) break;
            sum += i * 10 + j;
            count++;
        }
    }
    printf("%d %d\n", sum, count);
    return 0;
}
