/* Standalone perf probe for the STM32F429 target.
 *
 * Answers two questions the in-app instrumentation can't separate:
 *   1. Is the core actually running on the PLL, or did it fall back to HSI?
 *   2. Is DOOM's rotation pass slow because of the loop, or because of the
 *      environment it runs in (WC framebuffer mapping + LTDC bus contention)?
 *
 * Built by profiling.sh apply.
 */
#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#define SCREENWIDTH  320
#define SCREENHEIGHT 200
#define PANEL_W      240
#define PANEL_H      320

/* These mirror i_video.c's globals rather than being constants. The rotation
 * loop sits right at the edge of the register file, so whether the offset and
 * stride are foldable changes how much the allocator spills -- an earlier
 * version of this file used constants here, allocated more easily than the real
 * loop, and reported the opposite of what the real one did. Keep them global. */
struct { int line_length; } finfo = { PANEL_W };
int dg_x_offset = 0;

#define BW_BYTES (256 * 1024)

static uint64_t now_us(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000000ull + ts.tv_nsec / 1000;
}

/* 16 dependent adds + subs + bne = 18 instructions per iteration, no memory
 * operands. Still fetches ~40 bytes of code per iteration from wherever .text
 * lives, so the result is an instruction rate, not a pure core-clock reading. */
static uint32_t alu_bench(uint32_t iters)
{
    uint32_t a = 1, b = 2, c = 3, d = 4;
    __asm__ volatile(
        "1:\n\t"
        "add %[a], %[a], %[b]\n\t" "add %[b], %[b], %[c]\n\t"
        "add %[c], %[c], %[d]\n\t" "add %[d], %[d], %[a]\n\t"
        "add %[a], %[a], %[b]\n\t" "add %[b], %[b], %[c]\n\t"
        "add %[c], %[c], %[d]\n\t" "add %[d], %[d], %[a]\n\t"
        "add %[a], %[a], %[b]\n\t" "add %[b], %[b], %[c]\n\t"
        "add %[c], %[c], %[d]\n\t" "add %[d], %[d], %[a]\n\t"
        "add %[a], %[a], %[b]\n\t" "add %[b], %[b], %[c]\n\t"
        "add %[c], %[c], %[d]\n\t" "add %[d], %[d], %[a]\n\t"
        "subs %[n], %[n], #1\n\t"
        "bne 1b\n\t"
        : [a] "+r"(a), [b] "+r"(b), [c] "+r"(c), [d] "+r"(d), [n] "+r"(iters)
        :
        : "cc");
    return a + b + c + d;
}

static uint32_t seq_read(const uint32_t * p, size_t words)
{
    uint32_t s = 0;
    for(size_t i = 0; i < words; i += 4) {
        s += p[i]; s += p[i + 1]; s += p[i + 2]; s += p[i + 3];
    }
    return s;
}

static void seq_write(uint32_t * p, size_t words, uint32_t v)
{
    for(size_t i = 0; i < words; i += 4) {
        p[i] = v; p[i + 1] = v; p[i + 2] = v; p[i + 3] = v;
    }
}

/* Touch one word per `stride_b` bytes -- the pattern the rotation's stores use
 * against the framebuffer. Isolates SDRAM row-miss cost from raw bandwidth. */
static uint32_t strided_read(const uint8_t * p, size_t bytes, size_t stride_b)
{
    uint32_t s = 0;
    for(size_t off = 0; off + 4 <= bytes; off += stride_b) s += *(const uint32_t *)(p + off);
    return s;
}

/* i_video.c's transpose, verbatim nesting: i outer (step 4), j inner.
 * Reads walk forward 4 bytes per inner step; stores jump back 4*stride.
 *
 * Parked in its own section so test [10] can copy the exact same machine code
 * into internal SRAM and run it there -- same instructions, same data, only the
 * fetch path differs. noinline keeps it a real function with a real entry point. */
__attribute__((section("rotcode"), noinline))
static void rot_i_outer(const uint8_t * line_in, uint8_t * line_out)
{
    const int stride = finfo.line_length;
    for(int i = 0; i < SCREENHEIGHT; i += 4) {
        const uint32_t * line_in_ = (const uint32_t *)(line_in + i * SCREENWIDTH);
        for(int j = 0; j << 2 < SCREENWIDTH; j++) {
            const uint32_t * p_in = line_in_ + j;
            uint32_t in0_0 = (*p_in) >> 24, in0_1 = (*p_in >> 16) & 255,
                     in0_2 = (*p_in >> 8) & 255, in0_3 = (*p_in) & 255;
            p_in += SCREENWIDTH >> 2;
            uint32_t in1_0 = (*p_in) >> 24, in1_1 = (*p_in >> 16) & 255,
                     in1_2 = (*p_in >> 8) & 255, in1_3 = (*p_in) & 255;
            p_in += SCREENWIDTH >> 2;
            uint32_t in2_0 = (*p_in) >> 24, in2_1 = (*p_in >> 16) & 255,
                     in2_2 = (*p_in >> 8) & 255, in2_3 = (*p_in) & 255;
            p_in += SCREENWIDTH >> 2;
            uint32_t in3_0 = (*p_in) >> 24, in3_1 = (*p_in >> 16) & 255,
                     in3_2 = (*p_in >> 8) & 255, in3_3 = (*p_in) & 255;

            uint8_t * p_out = line_out + (SCREENWIDTH - 1 - 4 * j) * stride + dg_x_offset + i;
            *(uint32_t *)(p_out             ) = (in3_3 << 24) | (in2_3 << 16) | (in1_3 << 8) | in0_3;
            *(uint32_t *)(p_out -     stride) = (in3_2 << 24) | (in2_2 << 16) | (in1_2 << 8) | in0_2;
            *(uint32_t *)(p_out - 2 * stride) = (in3_1 << 24) | (in2_1 << 16) | (in1_1 << 8) | in0_1;
            *(uint32_t *)(p_out - 3 * stride) = (in3_0 << 24) | (in2_0 << 16) | (in1_0 << 8) | in0_0;
        }
    }
}

/* Two source rows per outer step instead of four: 8 uint32 live in the inner
 * loop instead of 16, at the cost of 16-bit stores (half a word per output
 * column) and twice as many iterations. Trades store width for register
 * pressure -- on this target a spill costs ~48 cycles, so the trade may pay. */
static void rot_2row(const uint8_t * line_in, uint8_t * line_out)
{
    const int stride = finfo.line_length;
    for(int i = 0; i < SCREENHEIGHT; i += 2) {
        const uint32_t * line_in_ = (const uint32_t *)(line_in + i * SCREENWIDTH);
        for(int j = 0; j << 2 < SCREENWIDTH; j++) {
            const uint32_t * p_in = line_in_ + j;
            uint32_t in0_0 = (*p_in) >> 24, in0_1 = (*p_in >> 16) & 255,
                     in0_2 = (*p_in >> 8) & 255, in0_3 = (*p_in) & 255;
            p_in += SCREENWIDTH >> 2;
            uint32_t in1_0 = (*p_in) >> 24, in1_1 = (*p_in >> 16) & 255,
                     in1_2 = (*p_in >> 8) & 255, in1_3 = (*p_in) & 255;

            uint8_t * p_out = line_out + (SCREENWIDTH - 1 - 4 * j) * stride + dg_x_offset + i;
            *(uint16_t *)(p_out             ) = (in1_3 << 8) | in0_3;
            *(uint16_t *)(p_out -     stride) = (in1_2 << 8) | in0_2;
            *(uint16_t *)(p_out - 2 * stride) = (in1_1 << 8) | in0_1;
            *(uint16_t *)(p_out - 3 * stride) = (in1_0 << 8) | in0_0;
        }
    }
}

/* Same arithmetic, nesting swapped: j outer, i inner. Stores now walk forward
 * 4 bytes per inner step (200 contiguous bytes per j) and the reads take the
 * 1280-byte stride instead. Identical output, opposite memory behaviour. */
static void rot_j_outer(const uint8_t * line_in, uint8_t * line_out)
{
    const int stride = finfo.line_length;
    for(int j = 0; j << 2 < SCREENWIDTH; j++) {
        uint8_t * col_out = line_out + (SCREENWIDTH - 1 - 4 * j) * stride + dg_x_offset;
        for(int i = 0; i < SCREENHEIGHT; i += 4) {
            const uint32_t * p_in = (const uint32_t *)(line_in + i * SCREENWIDTH) + j;
            uint32_t in0_0 = (*p_in) >> 24, in0_1 = (*p_in >> 16) & 255,
                     in0_2 = (*p_in >> 8) & 255, in0_3 = (*p_in) & 255;
            p_in += SCREENWIDTH >> 2;
            uint32_t in1_0 = (*p_in) >> 24, in1_1 = (*p_in >> 16) & 255,
                     in1_2 = (*p_in >> 8) & 255, in1_3 = (*p_in) & 255;
            p_in += SCREENWIDTH >> 2;
            uint32_t in2_0 = (*p_in) >> 24, in2_1 = (*p_in >> 16) & 255,
                     in2_2 = (*p_in >> 8) & 255, in2_3 = (*p_in) & 255;
            p_in += SCREENWIDTH >> 2;
            uint32_t in3_0 = (*p_in) >> 24, in3_1 = (*p_in >> 16) & 255,
                     in3_2 = (*p_in >> 8) & 255, in3_3 = (*p_in) & 255;

            uint8_t * p_out = col_out + i;
            *(uint32_t *)(p_out             ) = (in3_3 << 24) | (in2_3 << 16) | (in1_3 << 8) | in0_3;
            *(uint32_t *)(p_out -     stride) = (in3_2 << 24) | (in2_2 << 16) | (in1_2 << 8) | in0_2;
            *(uint32_t *)(p_out - 2 * stride) = (in3_1 << 24) | (in2_1 << 16) | (in1_1 << 8) | in0_1;
            *(uint32_t *)(p_out - 3 * stride) = (in3_0 << 24) | (in2_0 << 16) | (in1_0 << 8) | in0_0;
        }
    }
}

/* Ticks once per CLOCK_MONOTONIC second, ten times, so a stopwatch can check
 * the kernel timer against real time. sleep() and clock_gettime() share that
 * timer, so they agree with each other even when both are wrong -- only an
 * outside reference catches it. Everything the other tests report is divided
 * by this clock, so a 4x-slow timer inflates every result by 4x. */
static void clock_sanity(void)
{
    printf("\n--- clock sanity check ---\n");
    printf("START A STOPWATCH NOW. Ten ticks follow, one per second.\n");
    printf("Tick 10 should land on 10 real seconds; if it doesn't, the kernel\n");
    printf("timer is off and every number below is scaled by the same error.\n\n");
    fflush(stdout);

    uint64_t t0 = now_us();
    for(int s = 1; s <= 10; s++) {
        uint64_t target = t0 + (uint64_t)s * 1000000ull;
        for(uint64_t now = now_us(); now < target; now = now_us()) usleep(target - now);
        uint64_t el = now_us() - t0;
        printf("  tick %2d    clock says %llu.%03llu s\n", s,
               (unsigned long long)(el / 1000000ull),
               (unsigned long long)((el / 1000ull) % 1000ull));
        fflush(stdout);
    }
    printf("\nStopwatch ~10 s -> timer is sound, results below are valid.\n");
    printf("Stopwatch far from 10 s -> divide/multiply everything accordingly.\n\n");
    fflush(stdout);
}

/* Instruction-fetch probe. Both bodies are 64 NOPs + the same 2-instruction
 * loop tail, so they issue an identical number of identical 1-cycle
 * instructions; only the encoding width differs, which doubles the bytes the
 * core must pull in. Cortex-M4 has no instruction cache, so if fetch is the
 * limiter the wide version takes twice as long and both report the same
 * bytes/s. If the core were issue-limited instead, both would take the same
 * time and the wide version would report double the bytes/s. */
#define CORE_HZ 168000000ull      /* afboot PLL: 8MHz HSE /8 *336 /2, HPRE=/1 */
#define FETCH_NOPS 64
#define STR_(x) #x
#define STR(x) STR_(x)

static void fetch_narrow(uint32_t iters)
{
    __asm__ volatile(
        "1:\n\t" ".rept " STR(FETCH_NOPS) "\n\t" "nop\n\t" ".endr\n\t"
        "subs %[n], %[n], #1\n\t"
        "bne.w 1b\n\t"
        : [n] "+r"(iters) : : "cc");
}

static void fetch_wide(uint32_t iters)
{
    __asm__ volatile(
        "1:\n\t" ".rept " STR(FETCH_NOPS) "\n\t" "nop.w\n\t" ".endr\n\t"
        "subs %[n], %[n], #1\n\t"
        "bne.w 1b\n\t"
        : [n] "+r"(iters) : : "cc");
}

static void run_fetch(const char * tag, void (*fn)(uint32_t), unsigned nop_bytes)
{
    unsigned reps = 1;
    uint64_t dt;
    for(;;) {
        uint64_t t0 = now_us();
        fn(reps * 1000u);
        dt = now_us() - t0;
        if(dt >= 300000ull || reps > (1u << 16)) break;
        reps *= 4;
    }
    uint64_t iter   = (uint64_t)reps * 1000ull;
    uint64_t instrs = iter * (FETCH_NOPS + 2);              /* nops + subs + bne */
    uint64_t bytes  = iter * (FETCH_NOPS * nop_bytes + 6);  /* subs 2B + bne.w 4B */
    uint64_t cyc    = CORE_HZ * dt / 1000000ull;
    printf("%s: %llu.%02llu MB/s fetch, %llu.%02llu cycles/instr\n", tag,
           (unsigned long long)(bytes / dt), (unsigned long long)((bytes * 100 / dt) % 100),
           (unsigned long long)(cyc / instrs), (unsigned long long)((cyc * 100 / instrs) % 100));
}

static volatile uint32_t g_sink;

/* Scale reps until the run clears min_us, so a coarse clock can't distort it. */
static uint64_t time_reps(void (*body)(void *), void * arg, uint64_t min_us, unsigned * reps_out)
{
    unsigned reps = 1;
    for(;;) {
        uint64_t t0 = now_us();
        for(unsigned r = 0; r < reps; r++) body(arg);
        uint64_t dt = now_us() - t0;
        if(dt >= min_us || reps > (1u << 20)) { *reps_out = reps; return dt; }
        reps *= 4;
    }
}

struct rotarg { const uint8_t * in; uint8_t * out; };
static void run_rot_i(void * a) { struct rotarg * r = a; rot_i_outer(r->in, r->out); }
static void run_rot_j(void * a) { struct rotarg * r = a; rot_j_outer(r->in, r->out); }
static void run_rot_2(void * a) { struct rotarg * r = a; rot_2row(r->in, r->out); }

/* ---- [10] run the same rotation out of internal SRAM ----
 *
 * The board has 192 KB of zero-wait-state SRAM at 0x20000000 that Linux does not
 * know about: the dts declares only the 8 MB SDRAM, so nothing allocates from it.
 * No MMU and no MPU (CONFIG_ARM_MPU is off, and afboot never calls mpu_config for
 * this board), so a plain pointer reaches it -- /dev/mem is not needed.
 *
 * Under FDPIC a function "pointer" is the address of a descriptor {code, got},
 * not of the code, so the copy has to rebuild a descriptor: new code address,
 * original GOT, Thumb bit set. Every assumption here is checked at runtime and
 * the test reports why it bailed rather than jumping somewhere wrong -- with no
 * MPU there is no fault to catch a bad jump, it just corrupts the system. */
#define SRAM_BASE 0x20020000u     /* SRAM3: 64 KB, well clear of anything afboot used low down */
#define SRAM_SIZE 0x10000u

extern char __start_rotcode[], __stop_rotcode[];
typedef void (*rot_fn)(const uint8_t *, uint8_t *);
static rot_fn g_sram_rot;
static void run_rot_sram(void * a) { struct rotarg * r = a; g_sram_rot(r->in, r->out); }

static int sram_writable(void)
{
    volatile uint32_t * p = (volatile uint32_t *)SRAM_BASE;
    size_t last = SRAM_SIZE / 4 - 1;
    p[0] = 0xA5A5A5A5u;
    p[1] = 0x5A5A5A5Au;                       /* distinct: catches address aliasing */
    p[last] = 0xDEADBEEFu;
    return p[0] == 0xA5A5A5A5u && p[1] == 0x5A5A5A5Au && p[last] == 0xDEADBEEFu;
}

static const char * sram_rot_setup(void)
{
    size_t len = (size_t)(__stop_rotcode - __start_rotcode);
    if(len == 0 || len > SRAM_SIZE) return "rotcode section size implausible";
    if(!sram_writable()) return "SRAM at 0x20020000 did not read back what was written";

    void ** desc = (void **)rot_i_outer;      /* FDPIC: this is the descriptor */
    char * code = (char *)((uintptr_t)desc[0] & ~(uintptr_t)1);
    if(code < __start_rotcode || code >= __stop_rotcode)
        return "descriptor[0] is not inside rotcode -- FDPIC layout differs, not copying";

    memcpy((void *)SRAM_BASE, __start_rotcode, len);
    __asm__ volatile("dsb\n\tisb" ::: "memory");   /* no caches on M4, but order the writes */

    static void * newdesc[2];
    newdesc[0] = (void *)((SRAM_BASE + (uintptr_t)(code - __start_rotcode)) | 1u);
    newdesc[1] = desc[1];                     /* same GOT, so globals still resolve */
    g_sram_rot = (rot_fn)newdesc;
    return NULL;
}

int main(void)
{
    uint8_t  * src = malloc(SCREENWIDTH * SCREENHEIGHT);
    uint8_t  * dst = malloc(PANEL_W * PANEL_H);
    uint32_t * bw  = malloc(BW_BYTES);
    if(!src || !dst || !bw) {
        fprintf(stderr, "sysbench: allocation failed (need ~%u KB)\n",
                (unsigned)((SCREENWIDTH * SCREENHEIGHT + PANEL_W * PANEL_H + BW_BYTES) / 1024));
        return 1;
    }
    for(int i = 0; i < SCREENWIDTH * SCREENHEIGHT; i++) src[i] = (uint8_t)i;
    memset(dst, 0, PANEL_W * PANEL_H);
    memset(bw, 1, BW_BYTES);

    printf("=== sysbench: STM32F429 core + SDRAM ===\n");

    clock_sanity();

    /* 1. instruction rate */
    {
        unsigned reps = 1;
        uint64_t dt;
        for(;;) {
            uint64_t t0 = now_us();
            g_sink = alu_bench(reps * 10000u);
            dt = now_us() - t0;
            if(dt >= 300000ull || reps > (1u << 16)) break;
            reps *= 4;
        }
        uint64_t instr = (uint64_t)reps * 10000ull * 18ull;
        printf("[1] ALU loop    : %llu instr in %llu us -> %llu.%02llu MIPS\n",
               (unsigned long long)instr, (unsigned long long)dt,
               (unsigned long long)(instr / dt), (unsigned long long)((instr * 100 / dt) % 100));
    }

    /* 2-4. SDRAM behaviour */
    {
        size_t words = BW_BYTES / 4;
        unsigned reps = 1;
        uint64_t dt;
        for(;;) {
            uint64_t t0 = now_us();
            for(unsigned r = 0; r < reps; r++) g_sink = seq_read(bw, words);
            dt = now_us() - t0;
            if(dt >= 300000ull || reps > (1u << 16)) break;
            reps *= 4;
        }
        printf("[2] seq read    : %llu KB/s\n",
               (unsigned long long)((uint64_t)reps * BW_BYTES * 1000ull / dt));

        reps = 1;
        for(;;) {
            uint64_t t0 = now_us();
            for(unsigned r = 0; r < reps; r++) seq_write(bw, words, 0x5A5A5A5A);
            dt = now_us() - t0;
            if(dt >= 300000ull || reps > (1u << 16)) break;
            reps *= 4;
        }
        printf("[3] seq write   : %llu KB/s\n",
               (unsigned long long)((uint64_t)reps * BW_BYTES * 1000ull / dt));

        reps = 1;
        for(;;) {
            uint64_t t0 = now_us();
            for(unsigned r = 0; r < reps; r++) g_sink = strided_read((uint8_t *)bw, BW_BYTES, 960);
            dt = now_us() - t0;
            if(dt >= 300000ull || reps > (1u << 16)) break;
            reps *= 4;
        }
        uint64_t touches = (uint64_t)reps * (BW_BYTES / 960);
        printf("[4] strided read: %llu ns per 960B-strided access\n",
               (unsigned long long)(dt * 1000ull / touches));
    }

    /* 5-6. the actual rotation, both nestings, into ordinary SDRAM */
    {
        struct rotarg a = { src, dst };
        unsigned reps;
        uint64_t dt = time_reps(run_rot_i, &a, 300000ull, &reps);
        printf("[5] rot 4row    : %llu us per frame  (current code, 16 live, 32-bit stores)\n",
               (unsigned long long)(dt / reps));
        dt = time_reps(run_rot_j, &a, 300000ull, &reps);
        printf("[6] rot j-outer : %llu us per frame  (swapped nesting)\n",
               (unsigned long long)(dt / reps));
        dt = time_reps(run_rot_2, &a, 300000ull, &reps);
        printf("[9] rot 2row    : %llu us per frame  (8 live, 16-bit stores)\n",
               (unsigned long long)(dt / reps));

        /* [10] identical code, executed from SRAM instead of SDRAM */
        const char * why = sram_rot_setup();
        if(why) {
            printf("[10] rot in SRAM: skipped -- %s\n", why);
        }
        else {
            /* correctness first: a fast wrong answer is worth nothing */
            uint8_t * ref = (uint8_t *)bw;             /* bandwidth tests are done with it */
            memset(dst, 0, PANEL_W * PANEL_H);
            memset(ref, 0, PANEL_W * PANEL_H);
            rot_i_outer(src, dst);
            g_sram_rot(src, ref);
            if(memcmp(dst, ref, PANEL_W * PANEL_H) != 0) {
                printf("[10] rot in SRAM: FAILED -- output differs from the SDRAM copy\n");
            }
            else {
                struct rotarg sa = { src, dst };
                dt = time_reps(run_rot_sram, &sa, 300000ull, &reps);
                printf("[10] rot in SRAM: %llu us per frame  (same code, zero-wait fetch)\n",
                       (unsigned long long)(dt / reps));
            }
        }
    }

    /* 7-8. instruction fetch: same instructions, double the code bytes */
    run_fetch("[7] ifetch 16bit", fetch_narrow, 2);
    run_fetch("[8] ifetch 32bit", fetch_wide, 4);
    printf("    -> equal MB/s means fetch-bound; [8] double [7] means issue-bound\n");

    free(src); free(dst); free(bw);
    return 0;
}
