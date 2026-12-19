/* Adapted from c-testsuite tests/single-exec/00004.c */
int main(void)
{
    int x;
    int *p;
    x = 4;
    p = &x;
    *p = 0;
    return *p;
}
