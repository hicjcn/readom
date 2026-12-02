/* SPDX-License-Identifier: GPL-2.0-only */
#include <stddef.h>

/* Freestanding ARM EABI program. No libc or dynamically loaded modules. */
enum {
    SYS_READ = 3, SYS_WRITE = 4, SYS_OPEN = 5, SYS_CLOSE = 6,
    SYS_MOUNT = 21, SYS_NANOSLEEP = 162,
    OPEN_READ = 0, OPEN_WRITE = 1, MOUNT_FLAGS = 14, /* nosuid,nodev,noexec */
    INTERRUPTED = -4,
};

struct sleep_time {
    long seconds;
    long nanoseconds;
};

static const char brightness[] = "/sys/class/backlight/bl/brightness";

static inline long syscall5(long number, long a, long b, long c, long d, long e)
{
    register long r0 asm("r0") = a;
    register long r1 asm("r1") = b;
    register long r2 asm("r2") = c;
    register long r3 asm("r3") = d;
    register long r4 asm("r4") = e;
    register long r7 asm("r7") = number;

    asm volatile("svc #0" : "+r" (r0) : "r" (r1), "r" (r2), "r" (r3), "r" (r4), "r" (r7) : "memory", "cc");
    return r0;
}

static inline long syscall3(long number, long a, long b, long c)
{
    return syscall5(number, a, b, c, 0, 0);
}

static void wait_two_seconds(void)
{
    struct sleep_time delay = { 2, 0 };

    while (syscall3(SYS_NANOSLEEP, (long)&delay, (long)&delay, 0) == INTERRUPTED) { }
}

static long read_brightness(char *value, long capacity)
{
    long fd = syscall3(SYS_OPEN, (long)brightness, OPEN_READ, 0);
    long i, length;
    unsigned int level = 0;

    if (fd < 0)
        return 0;
    length = syscall3(SYS_READ, fd, (long)value, capacity);
    syscall3(SYS_CLOSE, fd, 0, 0);
    if (length < 2 || length > 5 || value[length - 1] != '\n')
        return 0;
    for (i = 0; i < length - 1; ++i) {
        if (value[i] < '0' || value[i] > '9')
            return 0;
        level = level * 10 + (value[i] - '0');
    }
    return level <= 2047 ? length : 0;
}

static int set_brightness(const char *value, long length)
{
    long fd = syscall3(SYS_OPEN, (long)brightness, OPEN_WRITE, 0);
    long written;

    if (fd < 0)
        return 0;
    written = syscall3(SYS_WRITE, fd, (long)value, length);
    syscall3(SYS_CLOSE, fd, 0, 0);
    return written == length;
}

#define CONSOLE(message) syscall3(SYS_WRITE, 1, (long)(message), sizeof(message) - 1)

void pw4_frontlight_signal(void)
{
    static const char sysfs[] = "sysfs";
    static const struct {
        const char *value;
        long length;
    } levels[] = { { "64\n", 3 }, { "512\n", 4 }, { "64\n", 3 }, { "512\n", 4 } };
    char original[8];
    long length;
    size_t step;

    if (syscall5(SYS_MOUNT, (long)sysfs, (long)"/sys", (long)sysfs, MOUNT_FLAGS, 0) < 0 ||
        !(length = read_brightness(original, sizeof(original)))) {
        CONSOLE("READOM PW4 FRONTLIGHT UNAVAILABLE\n");
        return;
    }
    for (step = 0; step < sizeof(levels) / sizeof(levels[0]); ++step) {
        if (!set_brightness(levels[step].value, levels[step].length))
            break;
        wait_two_seconds();
    }
    if (!set_brightness(original, length))
        CONSOLE("READOM PW4 FRONTLIGHT RESTORE FAILED\n");
    else if (step == sizeof(levels) / sizeof(levels[0]))
        CONSOLE("READOM PW4 FRONTLIGHT SIGNAL COMPLETE\n");
    else
        CONSOLE("READOM PW4 FRONTLIGHT SIGNAL FAILED\n");
}
