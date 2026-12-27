// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "../runtime/kernel.h"

typedef unsigned long key_t;
typedef void *thread_t;
typedef struct { address opaque[8]; } mutex_t;
extern int pthread_mutex_init(mutex_t *, const void *);
extern int pthread_mutex_destroy(mutex_t *);
extern int pthread_mutex_lock(mutex_t *);
extern int pthread_mutex_trylock(mutex_t *);
extern int pthread_mutex_unlock(mutex_t *);
extern int pthread_create(thread_t *, const void *, void *(*)(void *), void *);
extern int pthread_join(thread_t, void **);
extern void pthread_exit(void *) __attribute__((noreturn));
extern thread_t pthread_self(void);
extern int pthread_main_np(void);
extern int pthread_key_create(key_t *, void (*)(void *));
extern int pthread_key_delete(key_t);
extern void *pthread_getspecific(key_t);
extern int pthread_setspecific(key_t, const void *);
extern void *pthread_get_stackaddr_np(thread_t);
extern address pthread_get_stacksize_np(thread_t);
extern void *_platform_memmove(void *, const void *, address);
extern void *_platform_memset(void *, int, address);
extern int _platform_memcmp(const void *, const void *, address);

static inline volatile address *slots(void) {
    volatile address *tsd;
    __asm volatile("mrs %0, tpidrro_el0" : "=r"(tsd));
    return tsd;
}
