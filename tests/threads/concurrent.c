// SPDX-License-Identifier: GPL-3.0-or-later
#include "thread.h"

// The argument lives on the main thread's stack. Both JITs access the same
// mutex, counter, and exclusive reservation granule via different registers.
struct totals {
    mutex_t lock;
    unsigned counter, atomic;
    unsigned passes, failure;
    thread_t parent;
    int *error;
};
static key_t key;
static thread_t worker;

// Exercise the scalar and vector callback ABIs with reservations on each
// thread's own stack. The shared 32-bit case below contends on one address.
static int widths(void) {
    _Alignas(16) address pair[2] = {0x10000, 0x20000};
    address a, b;
    unsigned retry;
    __asm volatile("1: ldaxrb %w0, [%3]\nadd %w0, %w0, #1\n"
                   "stlxrb %w2, %w0, [%3]\ncbnz %w2, 1b\n"
                   "2: ldaxrh %w0, [%3]\nadd %w0, %w0, #0x100\n"
                   "stlxrh %w2, %w0, [%3]\ncbnz %w2, 2b\n"
                   "3: ldaxr %0, [%3]\nadd %0, %0, #1\n"
                   "stlxr %w2, %0, [%3]\ncbnz %w2, 3b\n"
                   "4: ldaxp %0, %1, [%3]\nadd %1, %1, #9\n"
                   "stlxp %w2, %1, %0, [%3]\ncbnz %w2, 4b\n"
                   : "=&r"(a), "=&r"(b), "=&r"(retry) : "r"(pair) : "memory");
    return pair[0] == 0x20009 && pair[1] == 0x10102;
}

static int add(struct totals *t) {
    if (!widths()) return 3;
    for (unsigned i = 0; i != 128; ++i) {
        if (pthread_mutex_lock(&t->lock)) return 1;
        ++t->counter;
        if (pthread_mutex_unlock(&t->lock)) return 2;
        unsigned sum, retry;
        __asm volatile("1: ldaxr %w0, [%2]\n"
                       "add %w0, %w0, #1\n"
                       "stlxr %w1, %w0, [%2]\n"
                       "cbnz %w1, 1b\n" : "=&r"(sum), "=&r"(retry) : "r"(&t->atomic) : "memory");
    }
    return 0;
}

static void cleanup(void *arg) {
    struct totals *t = arg;
    if (pthread_main_np() || pthread_self() != worker || pthread_getspecific(key) ||
        *__error() != 22 || pthread_setspecific(key, arg)) ++t->failure;
    ++t->passes; // Must stop at four even though the value is reinstalled.
}

static void *increment(void *arg) {
    struct totals *t = arg;
    const address top = (address)pthread_get_stackaddr_np(pthread_self());
    const address size = pthread_get_stacksize_np(pthread_self());
    void *local = 0;
    if (!top || !size || (address)&local >= top || (address)&local < top - size ||
        (address)t >= top - size || pthread_self() != worker || t->parent == worker ||
        pthread_main_np() || slots()[766] != 2 || *__error() || __error() == t->error ||
        munmap(3, 1) != -1 || *__error() != 22 || pthread_getspecific(key) ||
        pthread_setspecific(key, t) || pthread_getspecific(key) != t ||
        pthread_join(worker, &local) != 11 || pthread_create(0, 0, increment, arg) != 22 ||
        add(t)) return 0;
    return (void *)0x1234567887654321UL;
}

static void *again(void *arg) {
    if (*__error() || pthread_getspecific(key) || !arg) return 0;
    pthread_exit(arg);
}

int main(void) {
    struct totals state;
    _platform_memset(&state, 0, sizeof state);
    state.parent = pthread_self();
    state.error = __error();
    *state.error = 123;
    CHECK(!pthread_key_create(&key, cleanup) && !pthread_setspecific(key, state.parent), 181);
    CHECK(!pthread_mutex_init(&state.lock, 0) && !pthread_mutex_trylock(&state.lock), 182);
    CHECK(pthread_mutex_init(&state.lock, 0) == 16 && pthread_mutex_trylock(&state.lock) == 16 &&
          pthread_mutex_destroy(&state.lock) == 16 && pthread_mutex_lock(&state.lock) == 11, 183);
    CHECK(!pthread_create(&worker, 0, increment, &state), 184);
    thread_t other = 0;
    CHECK(pthread_create(&other, 0, increment, &state) == 35 && !other, 185);
    CHECK(!pthread_mutex_unlock(&state.lock) && !add(&state), 186);
    void *answer = 0;
    CHECK(!pthread_join(worker, &answer) && (address)answer == 0x1234567887654321UL, 187);
    CHECK(!state.failure && state.passes == 4 && state.counter == 256 && state.atomic == 256, 188);
    CHECK(*__error() == 123 && pthread_getspecific(key) == state.parent, 189);
    CHECK(pthread_join(worker, 0) == 3 && !pthread_mutex_destroy(&state.lock), 190);
    CHECK(pthread_mutex_lock(&state.lock) == 22 && pthread_mutex_unlock(&state.lock) == 22, 191);
    CHECK(!pthread_create(&other, 0, again, &state) && worker != other, 192);
    CHECK(pthread_join(worker, 0) == 3 && !pthread_join(other, &answer) && answer == &state, 193);
    CHECK(!pthread_key_delete(key) && state.passes == 4, 194);
    static const char out[] = "threads=2 counter=256 exclusive=256 destructors=4 errno=ok\n";
    CHECK(trap(4, 1, (address)out, sizeof out - 1, 0, 0, 0, 0, 0) == sizeof out - 1, 195);
    return 44;
}
