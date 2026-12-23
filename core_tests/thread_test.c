/* thread_test.c: one loaded plan, run by several threads at once, under ThreadSanitizer.
 *
 * include/fcp/fcp.h says that any number of threads may run fcp_execute on one plan, each with its
 * own output and work arrays, and that they may share the input. Here four threads do so with every
 * golden plan that loads and is small enough to run, each in an order of its own, and every output
 * must be, bit for bit, what one thread alone gave. Each thread also loads the same blobs into
 * arenas of its own while the others run.
 *
 * Before that, one thread makes more than 10^4 calls of the core with ThreadSanitizer's allocator
 * counting: the core may neither allocate nor free.
 *
 * The core is built here once more with -fsanitize=thread, so its own loads and stores are watched.
 * The --race control shares the work arrays too, which the header forbids: the only accesses that
 * can collide are the core's, so its report shows that the instrumentation reached the core.
 *
 *     thread_test GOLDEN_DIR           the test: exit 0 if every output is right and nothing raced
 *     thread_test --race GOLDEN_DIR    the control: ThreadSanitizer must report a data race
 */
#include <dirent.h>
#include <pthread.h>
#include <sanitizer/allocator_interface.h>
#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "fcp/fcp.h"

enum { N_THREADS = 4, N_ROUNDS = 8, N_QUIET_ROUNDS = 100, MAX_PLANS = 256 };

/* A plan runs up to this W(P); core_tests/golden/ holds two that are far above it. */
#define MAX_WORK (UINT64_C(1) << 20)

typedef struct one_plan {
    char name[128];
    uint8_t *blob;
    uint64_t len;
    void *arena;
    const fcp_plan *plan;
    double *in[2];   /* shared by every thread, and written by none */
    double *want[2]; /* what one thread alone gives */
} one_plan;

static one_plan plans[MAX_PLANS];
static size_t n_plans;
static atomic_int waiting; /* threads at the start line */
static double *shared_work[2];

static void *need(void *p)
{
    if (p == NULL) {
        fprintf(stderr, "thread_test: out of memory\n");
        exit(2);
    }
    return p;
}

static double *array_of(uint64_t n)
{
    double *a = need(malloc((n + 1) * sizeof(double)));
    for (uint64_t k = 0; k < n; ++k)
        a[k] = -1.0;
    return a;
}

static int in_place(const fcp_plan *plan)
{
    return (fcp_plan_flags(plan) & FCP_PLAN_IN_PLACE) != 0;
}

/* Runs `plan` on p's input into out. */
static fcp_status run(const one_plan *p, const fcp_plan *plan, double *const out[2],
                      double *const work[2])
{
    const uint64_t n = fcp_plan_n(plan);
    const double *in[2] = {p->in[0], p->in[1]};
    if (in_place(plan)) {
        for (int c = 0; c < 2; ++c) {
            memcpy(out[c], in[c], n * sizeof(double));
            in[c] = out[c];
        }
    }
    return fcp_execute(plan, n, in[0], in[1], out[0], out[1], fcp_plan_work_elems(plan), work[0],
                       work[1]);
}

static int same(const one_plan *p, double *const out[2])
{
    const size_t bytes = fcp_plan_n(p->plan) * sizeof(double);
    return memcmp(out[0], p->want[0], bytes) == 0 && memcmp(out[1], p->want[1], bytes) == 0;
}

static int load(const one_plan *p, void **arena, const fcp_plan **plan)
{
    const uint64_t size = fcp_arena_size(p->len);
    *arena = need(aligned_alloc(FCP_ARENA_ALIGN, size));
    return fcp_load(p->len, p->blob, size, *arena, plan) == FCP_OK;
}

static uint8_t *read_file(const char *path, uint64_t *len)
{
    FILE *f = fopen(path, "rb");
    if (f == NULL) {
        fprintf(stderr, "thread_test: cannot open %s\n", path);
        exit(2);
    }
    uint64_t size = 0, cap = 4096;
    uint8_t *b = need(malloc(cap));
    for (size_t got = 0; (got = fread(b + size, 1, cap - size, f)) != 0;) {
        size += got;
        if (size == cap)
            b = need(realloc(b, cap *= 2));
    }
    fclose(f);
    *len = size;
    return b;
}

/* Every golden plan that loads and may run, with its input and its output from one thread. */
static void prepare(const char *dir)
{
    DIR *d = opendir(dir);
    if (d == NULL) {
        fprintf(stderr, "thread_test: no directory %s\n", dir);
        exit(2);
    }
    for (const struct dirent *e; (e = readdir(d)) != NULL;) {
        const char *dot = strrchr(e->d_name, '.');
        if (dot == NULL || strcmp(dot, ".blob") != 0)
            continue;
        one_plan p = {0};
        char path[1024];
        snprintf(path, sizeof path, "%s/%s", dir, e->d_name);
        snprintf(p.name, sizeof p.name, "%s", e->d_name);
        p.blob = read_file(path, &p.len);
        if (!load(&p, &p.arena, &p.plan) || fcp_plan_work(p.plan) > MAX_WORK) {
            free(p.arena);
            free(p.blob);
            continue;
        }
        const uint64_t n = fcp_plan_n(p.plan);
        double *work[2];
        for (int c = 0; c < 2; ++c) {
            p.in[c] = array_of(n);
            for (uint64_t k = 0; k < n; ++k)
                p.in[c][k] = (double)((k * 7 + (uint64_t)c * 3) % 11) - 5.0;
            p.want[c] = array_of(n);
            work[c] = array_of(fcp_plan_work_elems(p.plan));
        }
        if (run(&p, p.plan, p.want, work) != FCP_OK || n_plans == MAX_PLANS) {
            fprintf(stderr, "thread_test: %s does not run, or there are too many plans\n", p.name);
            exit(2);
        }
        free(work[0]), free(work[1]);
        plans[n_plans++] = p;
    }
    closedir(d);
}

/* ---- No allocation ----------------------------------------------------------------------- */

static int counting; /* only while one thread runs */
static uint64_t allocations;

static void on_malloc(const volatile void *at, size_t bytes)
{
    (void)at, (void)bytes;
    if (counting) /* no write from the threads that come later */
        ++allocations;
}

static void on_free(const volatile void *at)
{
    (void)at;
    if (counting)
        ++allocations;
}

/* Loads every plan again and runs it N_QUIET_ROUNDS times, and returns the calls made, or 0 if any
 * of them failed, allocated or freed. */
static uint64_t calls_without_allocating(void)
{
    if (__sanitizer_install_malloc_and_free_hooks(on_malloc, on_free) == 0)
        return 0;
    counting = 1; /* the control: one malloc and one free of the test's own */
    void *volatile block = malloc(16);
    free(block);
    counting = 0;
    if (allocations != 2) {
        fprintf(stderr, "thread_test: the allocator's hooks saw %llu calls, not 2\n",
                (unsigned long long)allocations);
        return 0;
    }
    uint64_t calls = 0;
    for (size_t i = 0; i < n_plans; ++i) {
        const one_plan *p = &plans[i];
        const uint64_t n = fcp_plan_n(p->plan), w = fcp_plan_work_elems(p->plan);
        const uint64_t size = fcp_arena_size(p->len);
        double *out[2] = {array_of(n), array_of(n)}, *work[2] = {array_of(w), array_of(w)};
        void *arena = need(aligned_alloc(FCP_ARENA_ALIGN, size));
        const fcp_plan *plan = NULL;
        allocations = 0;
        counting = 1;
        int ok = fcp_load(p->len, p->blob, size, arena, &plan) == FCP_OK;
        for (size_t round = 0; ok && round < N_QUIET_ROUNDS; ++round)
            ok = run(p, plan, out, work) == FCP_OK;
        counting = 0;
        if (!ok || allocations != 0) {
            fprintf(stderr, "%s: %s\n", p->name, ok ? "the core allocated or freed" : "failed");
            return 0;
        }
        calls += 1 + N_QUIET_ROUNDS;
        free(arena);
        for (int c = 0; c < 2; ++c)
            free(out[c]), free(work[c]);
    }
    return calls;
}

/* ---- Several threads --------------------------------------------------------------------- */

/* Every thread leaves this line at about the same time. Relaxed, so that ThreadSanitizer sees no
 * order between what they do after it. */
static void start_line(int threads)
{
    atomic_fetch_add_explicit(&waiting, 1, memory_order_relaxed);
    while (atomic_load_explicit(&waiting, memory_order_relaxed) < threads) {
    }
}

typedef struct thread_result {
    size_t number;
    uint64_t runs, loads, failures;
} thread_result;

static void *work_thread(void *arg)
{
    thread_result *r = arg;
    start_line(N_THREADS);
    for (size_t round = 0; round < N_ROUNDS; ++round) {
        for (size_t i = 0; i < n_plans; ++i) {
            /* Even threads go up and odd ones down, so that they meet on some plans and run
             * different ones side by side the rest of the time. */
            const size_t at = r->number % 2 == 0 ? i : n_plans - 1 - i;
            const one_plan *p = &plans[(at + r->number / 2) % n_plans];
            const uint64_t n = fcp_plan_n(p->plan), w = fcp_plan_work_elems(p->plan);
            double *out[2] = {array_of(n), array_of(n)}, *work[2] = {array_of(w), array_of(w)};
            const fcp_plan *plan = p->plan;
            void *arena = NULL;
            int ok = 1;
            if (round % 4 == 0) { /* a plan of its own, from the blob that all of them read */
                ok = load(p, &arena, &plan);
                ++r->loads;
            }
            if (!ok || run(p, plan, out, work) != FCP_OK || !same(p, out)) {
                ++r->failures;
                fprintf(stderr, "thread %zu: %s: not what one thread gives\n", r->number, p->name);
            }
            ++r->runs;
            free(arena);
            for (int c = 0; c < 2; ++c)
                free(out[c]), free(work[c]);
        }
    }
    return NULL;
}

static void *race_thread(void *arg)
{
    const one_plan *p = arg;
    const uint64_t n = fcp_plan_n(p->plan);
    double *out[2] = {array_of(n), array_of(n)};
    start_line(2);
    run(p, p->plan, out, shared_work);
    free(out[0]), free(out[1]);
    return NULL;
}

/* Two threads, one plan, and one pair of work arrays between them. */
static int race(void)
{
    const one_plan *p = NULL;
    for (size_t i = 0; i < n_plans; ++i)
        if (p == NULL || fcp_plan_work_elems(plans[i].plan) > fcp_plan_work_elems(p->plan))
            p = &plans[i];
    if (p == NULL || fcp_plan_work_elems(p->plan) == 0) {
        fprintf(stderr, "thread_test: no golden plan has work arrays\n");
        return 2;
    }
    for (int c = 0; c < 2; ++c)
        shared_work[c] = array_of(fcp_plan_work_elems(p->plan));
    pthread_t t[2];
    for (int i = 0; i < 2; ++i)
        if (pthread_create(&t[i], NULL, race_thread, (void *)(uintptr_t)p) != 0)
            return 2;
    for (int i = 0; i < 2; ++i)
        pthread_join(t[i], NULL);
    printf("the control ran %s\n", p->name);
    return 0;
}

int main(int argc, char **argv)
{
    const int control = argc == 3 && strcmp(argv[1], "--race") == 0;
    if (argc != 2 && !control) {
        fprintf(stderr, "usage: thread_test [--race] GOLDEN_DIR\n");
        return 2;
    }
    prepare(argv[argc - 1]);
    if (control)
        return race();
    const uint64_t quiet = calls_without_allocating();
    if (quiet < 10000) {
        printf("FAIL: %llu calls without an allocation, not 10^4\n", (unsigned long long)quiet);
        return 1;
    }
    pthread_t t[N_THREADS];
    thread_result r[N_THREADS] = {{0}};
    for (size_t i = 0; i < N_THREADS; ++i) {
        r[i].number = i;
        if (pthread_create(&t[i], NULL, work_thread, &r[i]) != 0) {
            fprintf(stderr, "thread_test: cannot start a thread\n");
            return 2;
        }
    }
    uint64_t runs = 0, loads = 0, failures = 0;
    for (size_t i = 0; i < N_THREADS; ++i) {
        pthread_join(t[i], NULL);
        runs += r[i].runs, loads += r[i].loads, failures += r[i].failures;
    }
    printf("%s: %zu plans, %llu calls with no allocation; %d threads, %llu runs, %llu loads, %llu "
           "failures\n",
           failures == 0 ? "ok" : "FAIL", n_plans, (unsigned long long)quiet, N_THREADS,
           (unsigned long long)runs, (unsigned long long)loads, (unsigned long long)failures);
    return failures != 0;
}
