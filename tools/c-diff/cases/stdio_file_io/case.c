/* C99 7.19.5 file operations */
#include <stdio.h>

int main(void) {
    FILE *f = fopen("c_diff_io.tmp", "w+b");
    if (f == NULL) return 2;
    if (fwrite("hello", 1, 5, f) != 5) return 3;
    if (fseek(f, 0, SEEK_SET) != 0) return 4;
    char buf[6];
    long n = (long)fread(buf, 1, 5, f);
    buf[n] = 0;
    fclose(f);
    remove("c_diff_io.tmp");
    printf("%ld %s\n", n, buf);
    return 0;
}
