/* Adapted from c-testsuite tests/single-exec/00006.c */
int main(void)
{
    int x;
    x = 50;
    while (x) x = x - 1;
    return x;
}
