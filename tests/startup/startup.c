// SPDX-License-Identifier: GPL-3.0-or-later
// Independent consumer of the public initializer ABI.
struct program_vars {
    const unsigned *header;
    int *argc;
    const char ***argv, ***environment, **name;
};
extern void record(unsigned);
extern unsigned order;
extern int configuration(void);
extern int enhancement(void) __attribute__((weak_import));
extern int extra_data __attribute__((weak_import));
extern int optional_value(void) __attribute__((weak_import));
static int initialized;

#ifndef AS_JOB
static int emit(const char *buf, unsigned length) {
    register unsigned long fd __asm("x0") = 1;
    register const char *p __asm("x1") = buf;
    register unsigned long n __asm("x2") = length;
    register unsigned long number __asm("x16") = 4;
    __asm volatile("svc #0x80" : "+r"(fd) : "r"(p), "r"(n), "r"(number) : "cc", "memory");
    return fd == length;
}
#endif

__attribute__((constructor))
static void app_init(int argc, const char **argv, const char **envp, const char **apple,
                     const struct program_vars *vars) {
    record(4);
    const char *name = argv[0];
    for (const char *p = name; *p; ++p)
        if (*p == '/') name = p + 1;
    if (!vars || !vars->header || vars->header[0] != 0xfeedfacf || vars->header[3] != 2 ||
        argc != 1 || *vars->argc != argc || *vars->argv != argv || *vars->environment != envp ||
        !apple[0] || *vars->name != name || argv[1] || *envp) return;
    if (order != (optional_value ? 12354u : 1234u)) return;
    if (!!enhancement != !!&extra_data) return;
    initialized = configuration();
    if (enhancement) initialized += enhancement() + extra_data;
    if (optional_value) initialized += optional_value();
#ifndef AS_JOB
    if (!(optional_value ? emit("init 12354\n", 11) : emit("init 1234\n", 10))) initialized = 0;
#endif
}

#ifdef AS_JOB
extern int run_job(void);
#endif
int main(void) {
#ifdef AS_JOB
    if (order != 12354 || initialized != 30) return 98;
    return run_job();
#else
    if (!initialized || !emit("main\n", 5)) return 99;
    return initialized;
#endif
}
