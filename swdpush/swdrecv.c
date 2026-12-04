/*
 * swdrecv: receive one file through the debugger (SWD) and write it to OUT.
 *
 * usage: swdrecv [-t IDLE_S] OUT
 *
 * The host (swdpush/swdpush.py) writes the file into two RAM buffers of this
 * process over SWD, and this program writes each full buffer to OUT. There is
 * no MMU, so the addresses printed here are the physical addresses the debugger
 * writes to. Nothing else on the board is touched: no kernel support, no
 * /dev/mem. The program is only started for a transfer and exits after it.
 *
 * Protocol: a block of 32-bit words, `ctl` below. Its address is printed as
 *   SWDRECV ctl=0x%08lx pid=%d
 * For chunk k = 1, 2, ...: the host waits until slot (k-1) % NSLOT has SEQ 0,
 * writes the data to that slot's buffer, then LEN, then SEQ = k. This program
 * writes the chunk to OUT and sets SEQ back to 0. After the last chunk the host
 * writes TOTAL = number of chunks, then EOF = 1. STATE ends as DONE or ERROR,
 * and this program stays until the host writes EOF = 2 (it has read STATE):
 * after exit the memory may be reused, and a late read would see garbage.
 * A transfer that makes no progress for IDLE_S seconds is an error, so a dead
 * host never leaves this program running.
 */
#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#define MAGIC   0x52445753u     /* "SWDR" */
#define VERSION 1u
#define NSLOT   2u
#define CHUNK   (32u * 1024u)

/* Word indices into ctl. Keep in sync with swdpush.py. */
enum {
    W_MAGIC, W_VERSION, W_PID, W_CHUNK, W_NSLOT,
    W_STATE,            /* this program: 1 receiving, 2 done, 3 error */
    W_ERR,              /* errno of the failure, or ETIMEDOUT */
    W_RECEIVED,         /* bytes written to OUT so far */
    W_TOTAL,            /* host: number of chunks sent */
    W_EOF,              /* host: 1 when TOTAL is valid, 2 when it has read STATE */
    W_SLOT0,            /* per slot: SEQ, LEN, ADDR_LO, ADDR_HI */
    W_COUNT = W_SLOT0 + 4 * NSLOT
};
enum { S_SEQ, S_LEN, S_ADDR_LO, S_ADDR_HI };
enum { ST_RECEIVING = 1, ST_DONE = 2, ST_ERROR = 3 };

static volatile uint32_t ctl[W_COUNT];

#define SLOT(i, f) ctl[W_SLOT0 + 4 * (i) + (f)]

static double now_s(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return t.tv_sec + t.tv_nsec / 1e9;
}

static double s_idle_s = 30;

/* Publish the result and keep ctl valid until the host has read it. */
static void finish(uint32_t state)
{
    __sync_synchronize();
    ctl[W_STATE] = state;
    double end = now_s() + s_idle_s;
    while(ctl[W_EOF] != 2 && now_s() < end) usleep(1000);
}

static int fail(const char * out, int fd, int err, const char * what)
{
    ctl[W_ERR] = (uint32_t)err;
    if(fd >= 0) close(fd);
    unlink(out);
    printf("SWDRECV error %s: %s\n", what, strerror(err));
    fflush(stdout);
    if(ctl[W_MAGIC] == MAGIC) finish(ST_ERROR);
    else ctl[W_STATE] = ST_ERROR;
    return 1;
}

static int write_all(int fd, const unsigned char * p, uint32_t n)
{
    while(n) {
        ssize_t w = write(fd, p, n);
        if(w < 0) {
            if(errno == EINTR) continue;
            return -1;
        }
        p += w;
        n -= (uint32_t)w;
    }
    return 0;
}

int main(int argc, char ** argv)
{
    int opt;
    while((opt = getopt(argc, argv, "t:")) != -1) {
        if(opt == 't') s_idle_s = atof(optarg);
        else {
            fprintf(stderr, "usage: swdrecv [-t IDLE_S] OUT\n");
            return 2;
        }
    }
    if(optind + 1 != argc) {
        fprintf(stderr, "usage: swdrecv [-t IDLE_S] OUT\n");
        return 2;
    }
    const char * out = argv[optind];

    unsigned char * buf[NSLOT];
    for(uint32_t i = 0; i < NSLOT; i++) {
        buf[i] = malloc(CHUNK);
        if(!buf[i]) return fail(out, -1, ENOMEM, "malloc");
        uintptr_t a = (uintptr_t)buf[i];
        SLOT(i, S_SEQ) = 0;
        SLOT(i, S_LEN) = 0;
        SLOT(i, S_ADDR_LO) = (uint32_t)a;
        SLOT(i, S_ADDR_HI) = (uint32_t)((uint64_t)a >> 32);
    }

    int fd = open(out, O_WRONLY | O_CREAT | O_TRUNC, 0600);
    if(fd < 0) return fail(out, -1, errno, "open");

    ctl[W_VERSION] = VERSION;
    ctl[W_PID] = (uint32_t)getpid();
    ctl[W_CHUNK] = CHUNK;
    ctl[W_NSLOT] = NSLOT;
    ctl[W_RECEIVED] = 0;
    ctl[W_TOTAL] = 0;
    ctl[W_EOF] = 0;
    ctl[W_STATE] = ST_RECEIVING;
    __sync_synchronize();
    ctl[W_MAGIC] = MAGIC;       /* last: the host only trusts a complete header */

    printf("SWDRECV ctl=0x%08lx pid=%d\n", (unsigned long)(uintptr_t)ctl, (int)getpid());
    fflush(stdout);

    uint32_t next = 1;
    double last = now_s();
    for(;;) {
        uint32_t i = (next - 1) % NSLOT;
        if(SLOT(i, S_SEQ) == next) {
            __sync_synchronize();
            uint32_t len = SLOT(i, S_LEN);
            if(len > CHUNK) return fail(out, fd, EINVAL, "chunk length");
            if(write_all(fd, buf[i], len)) return fail(out, fd, errno, "write");
            ctl[W_RECEIVED] += len;
            __sync_synchronize();
            SLOT(i, S_SEQ) = 0;
            next++;
            last = now_s();
            continue;
        }
        if(ctl[W_EOF]) {
            __sync_synchronize();
            if(next > ctl[W_TOTAL]) break;
        }
        if(now_s() - last > s_idle_s) return fail(out, fd, ETIMEDOUT, "no data from the host");
        usleep(1000);
    }

    if(fsync(fd)) return fail(out, fd, errno, "fsync");
    if(close(fd)) return fail(out, -1, errno, "close");
    printf("SWDRECV done bytes=%u\n", (unsigned)ctl[W_RECEIVED]);
    fflush(stdout);
    finish(ST_DONE);
    return 0;
}
