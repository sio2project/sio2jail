#include <stdio.h>
#include <sys/sysinfo.h>

int main() {
    struct sysinfo info;
    if (sysinfo(&info) != 0) {
        printf("FAILED\n");
        return 0;
    }
    printf("UPTIME %ld\n", (long)info.uptime);
    printf("RAM %s\n", info.totalram > 0 && info.mem_unit > 0 ? "OK" : "ZERO");
    return 0;
}
