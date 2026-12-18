#include <stdio.h>

int classify(int x) {
    switch (x) {
    case 0: return 10;
    case 1:
    case 2: return 20;
    default: return 30;
    }
}

int main(void) {
    int i = 0;
    while (i < 4) {
        printf("%d:%d\n", i, classify(i));
        i = i + 1;
    }
    return 0;
}
