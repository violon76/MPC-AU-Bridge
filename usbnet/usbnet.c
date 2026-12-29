/* usbnet addin: freestanding (no libc) LD_PRELOAD library for the MPC process.
   When loaded into /usr/bin/MPC it starts /data/mpc-addins/usbnet/usbnet.sh once, detached, with an empty environment.
   Does nothing in any other process, or if the file DISABLE exists next to it. */
#ifndef SCRIPT
#define SCRIPT "/data/mpc-addins/usbnet/usbnet.sh"
#endif
#ifndef DISABLE_FILE
#define DISABLE_FILE "/data/mpc-addins/usbnet/DISABLE"
#endif
#ifndef PROCNAME
#define PROCNAME "/usr/bin/MPC"
#endif
#if defined(__aarch64__)
#define NR_openat 56
#define NR_close 57
#define NR_read 63
#define NR_exit 93
#define NR_setsid 157
#define NR_clone 220
#define NR_execve 221
#define NR_wait4 260
#define NR_faccessat 48
#define NR_dup3 24
static long sc(long n, long a, long b, long c, long d) {
    register long x8 __asm__("x8") = n; register long x0 __asm__("x0") = a; register long x1 __asm__("x1") = b;
    register long x2 __asm__("x2") = c; register long x3 __asm__("x3") = d;
    __asm__ volatile("svc 0" : "+r"(x0) : "r"(x8), "r"(x1), "r"(x2), "r"(x3) : "memory", "cc");
    return x0;
}
#elif defined(__x86_64__)
#define NR_openat 257
#define NR_close 3
#define NR_read 0
#define NR_exit 60
#define NR_setsid 112
#define NR_clone 56
#define NR_execve 59
#define NR_wait4 61
#define NR_faccessat 269
#define NR_dup3 292
static long sc(long n, long a, long b, long c, long d) {
    long r; register long r10 __asm__("r10") = d;
    __asm__ volatile("syscall" : "=a"(r) : "0"(n), "D"(a), "S"(b), "d"(c), "r"(r10) : "rcx", "r11", "memory");
    return r;
}
#else
#error arch
#endif
#define AT_FDCWD (-100)
#define SIGCHLD 17
static void daemonize_exec(void) {
    char *argv[3]; char *envp[2];
    argv[0] = (char *)"sh"; argv[1] = (char *)SCRIPT; argv[2] = 0;
    envp[0] = (char *)"PATH=/usr/sbin:/usr/bin:/sbin:/bin"; envp[1] = 0;
    sc(NR_setsid, 0, 0, 0, 0);
    long fd = sc(NR_openat, AT_FDCWD, (long)"/dev/null", 2, 0);
    if (fd >= 0) { sc(NR_dup3, fd, 0, 0, 0); sc(NR_dup3, fd, 1, 0, 0); sc(NR_dup3, fd, 2, 0, 0); }
    for (int i = 3; i < 64; i++) sc(NR_close, i, 0, 0, 0);
    sc(NR_execve, (long)"/bin/sh", (long)argv, (long)envp, 0);
    sc(NR_exit, 127, 0, 0, 0);
}
__attribute__((constructor)) static void usbnet_init(void) {
    char buf[256]; int n = 0;
    long fd = sc(NR_openat, AT_FDCWD, (long)"/proc/self/cmdline", 0, 0);
    if (fd < 0) return;
    n = (int)sc(NR_read, fd, (long)buf, sizeof(buf) - 1, 0);
    sc(NR_close, fd, 0, 0, 0);
    if (n <= 0) return;
    buf[n] = 0;                                   /* argv[0] only (up to the first NUL) */
    const char *want = PROCNAME; int i = 0;
    for (; want[i]; i++) if (buf[i] != want[i]) return;
    if (buf[i] != 0) return;
    if (sc(NR_faccessat, AT_FDCWD, (long)DISABLE_FILE, 0, 0) == 0) return;
    long pid = sc(NR_clone, SIGCHLD, 0, 0, 0);    /* fork */
    if (pid < 0) return;
    if (pid == 0) {
        long p2 = sc(NR_clone, SIGCHLD, 0, 0, 0);
        if (p2 == 0) daemonize_exec();
        sc(NR_exit, 0, 0, 0, 0);
    }
    int st = 0; sc(NR_wait4, pid, (long)&st, 0, 0);
}
