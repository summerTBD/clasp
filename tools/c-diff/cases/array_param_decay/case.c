/* C99 6.7.5.3 function parameters: array types adjust to pointer types */
#include <stdio.h>

int size_param(int a[]) { return (int)sizeof(a); }

int sum1(int a[], int n) {
    int s = 0;
    for (int i = 0; i < n; i++) s += a[i];
    return s;
}

int size_row(int rows[][3]) { return (int)sizeof(rows[0]); }

int sum_rows(int rows[][3], int n) {
    int s = 0;
    for (int i = 0; i < n; i++)
        for (int j = 0; j < 3; j++) s += rows[i][j];
    return s;
}

int main(void) {
    int a[5] = {1, 2, 3, 4, 5};
    int m[2][3];
    m[0][0] = 1; m[0][1] = 2; m[0][2] = 3;
    m[1][0] = 4; m[1][1] = 5; m[1][2] = 6;
    printf("%d %d %d %d\n", size_param(a), sum1(a, 5), size_row(m), sum_rows(m, 2));
    return 0;
}
