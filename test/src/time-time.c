#include <stdio.h>
#include <time.h>

int main() {
    // time() is served by vDSO without RDTSC
    time_t t = time(NULL);
    if (t != (time_t)-1) {
        printf("OK %ld\n", (long)t);
    } else {
        printf("BLOCKED\n");
    }
    return 0;
}
