/* C99 7.21 string handling functions */
#include <stdio.h>
#include <string.h>

int main(void) {
    const char *s = "alpha";
    char a[8] = {'a', 'b', 'c', 0};
    printf("%d %d %d %d\n",
           (int)strlen(s), strcmp("abc", "abd") < 0,
           strncmp("abcx", "abcy", 3), (int)(strchr(s, 'p') - s));
    strcat(a, "de");
    printf("%s %d\n", a, (int)sizeof(a));
    return 0;
}
