#include <stdio.h>
#include <time.h>

int main() {
    // CLOCK_MONOTONIC_COARSE is served by vDSO without RDTSC
    struct timespec ts;
    int ret = clock_gettime(CLOCK_MONOTONIC_COARSE, &ts);
    if (ret == 0) {
        printf("OK %ld\n", ts.tv_sec);
    } else {
        printf("BLOCKED\n");
    }
    return 0;
}
