#include <stdio.h>
int grade(int x) {
    if (x < 0) return -1;
    else if (x < 10) return 0;
    else if (x < 20) return 1;
    else return 2;
}
int main(void) {
    int v[] = {-1, 0, 9, 10, 19, 20};
    for (int i = 0; i < 6; i++) printf("%d ", grade(v[i]));
    printf("\n");
    return 0;
}
