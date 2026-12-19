/* Adapted from c-testsuite tests/single-exec/00009.c */
int main(void)
{
    int x;
    x = 1;
    x = x * 10;
    x = x / 2;
    x = x % 3;
    return x - 2;
}
