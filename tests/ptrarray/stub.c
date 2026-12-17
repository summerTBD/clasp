/* C side: int[][3] is int (*)[3]. */
void fill_rows(int rows[][3], int count)
{
    for (int i = 0; i < 2; i++) {
        for (int j = 0; j < 3; j++) {
            rows[i][j] = i * 3 + j + 1;
        }
    }
}

int sum_rows(int rows[][3], int count)
{
    int total = 0;
    for (int i = 0; i < count; i++) {
        for (int j = 0; j < 3; j++) {
            total += rows[i][j];
        }
    }
    return total;
}

extern int clasp_sum_rows(int rows[][3], int count);
extern int clasp_sum_ptr(int (*rows)[3], int count);

int call_sum_rows(int rows[][3], int count)
{
    return clasp_sum_rows(rows, count);
}

int call_sum_ptr(int (*rows)[3], int count)
{
    return clasp_sum_ptr(rows, count);
}
