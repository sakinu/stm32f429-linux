/* Timestamps CLOCK_MONOTONIC, puts it in the environment, then execs the target.
 *
 * Everything before main() -- the kernel reading a 944 KB FDPIC binary off the
 * SD card, ld-musl relocating it and resolving libdrm/libts/libevdev -- is
 * invisible to instrumentation inside the program, because the program cannot
 * know when its own exec began. This hands it that instant.
 *
 * Usage: lvstart /root/lvglsim [args...]
 */
#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

int main(int argc, char ** argv)
{
    if(argc < 2) {
        fprintf(stderr, "usage: %s <program> [args...]\n", argv[0]);
        return 2;
    }

    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);

    static char env[64];
    snprintf(env, sizeof(env), "LV_T0=%llu",
             (unsigned long long)((uint64_t)ts.tv_sec * 1000000ull + ts.tv_nsec / 1000));
    putenv(env);

    execv(argv[1], &argv[1]);
    perror("lvstart: execv");
    return 1;
}
