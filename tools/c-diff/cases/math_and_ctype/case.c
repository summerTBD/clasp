/* C99 7.12 math and 7.4 character handling */
#include <stdio.h>
#include <math.h>
#include <ctype.h>

int main(void) {
    printf("%.4f %.4f %d %d %d\n",
           sqrt(2.25), fabs(-3.5),
           isalpha('A') != 0, isdigit('7') != 0, toupper('q'));
    return 0;
}
