#include "matrix.h"

#include <stdio.h>

int main() {
    if (!matrixSelfTest()) {
        printf("FAIL\n");
        return 1;
    }
    printf("OK\n");
    return 0;
}
