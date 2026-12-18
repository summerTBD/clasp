#include <stdio.h>
#include <stdint.h>
int main(void) {
    printf("%d %d %d %d %d %d %d %d\n",
           (int)sizeof(char), (int)sizeof(short), (int)sizeof(int),
           (int)sizeof(uint16_t), (int)sizeof(uint32_t), (int)sizeof(uint64_t),
           (int)sizeof(float), (int)sizeof(double));
    return 0;
}
