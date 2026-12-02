/* SPDX-License-Identifier: GPL-2.0-only */
#define _GNU_SOURCE
#define _FILE_OFFSET_BITS 64
#include <errno.h>
#include <fcntl.h>
#include <linux/fb.h>
#include <poll.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/klog.h>
#include <sys/mman.h>
#include <sys/mount.h>
#include <sys/reboot.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/sysmacros.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#include <ashmem.h>
#include <binder.h>

_Static_assert(sizeof(struct mxcfb_readom_info) == 64, "display startup ABI");
_Static_assert(MXCFB_SEND_UPDATE == 0x4050462e, "PW4 update ABI");

#ifdef PW4_FILE_RESULTS
#include "ram-file-log.h"
#endif
#ifndef PW4_STORAGE_ONLY
#define PW4_STORAGE_ONLY 0
#endif

static const char brightness[] = "/sys/class/backlight/bl/brightness";
static const char *stage = "mounts";
static const char *target = "-";
static unsigned failure_pulses = 1;
static unsigned passed;
#ifdef PW4_FILE_RESULTS
static int file_log_failed;
#endif
static int ipc_failed;
static void report(const char *status, int error);
enum outcome { RUNNING, PASSED, FAILED };
enum check { FRONTLIGHT = 1, BINDER = 2, ASHMEM = 4, PANEL_READY = 8, PANEL_REFRESH = 16 };

struct display_notice {
    const char *stage;
    unsigned pulses, checks;
    enum outcome result;
    int error;
};

static int display_pipe = -1;

static void notify_display(enum outcome result, int error)
{
    const struct display_notice notice = {stage, failure_pulses, passed, result, error};
    ssize_t bytes;

    do {
        bytes = write(display_pipe, &notice, sizeof(notice));
    } while (bytes < 0 && errno == EINTR);
    if (bytes != (ssize_t)sizeof(notice))
        _exit(1);
}

#ifdef PW4_USB_RESULTS
static const char *const stages[] = {"mounts", "frontlight", "binder_registration", "binder_node", "binder",
                                    "ashmem_node", "ashmem",
                                    "epdc_module", "fb_open",
                                    "fb_mode", "fb_geometry", "epdc_ready", "fb_map", "epdc_send", "epdc_wait",
                                    "complete"};
static const char *const outcomes[] = {"running", "pass", "fail"};
static unsigned *progress;

static void publish(enum outcome result, unsigned error)
{
    unsigned step = 0;

    if (!progress)
        return;
    while (step + 1 < sizeof(stages) / sizeof(stages[0]) && strcmp(stages[step], stage))
        ++step;
    __atomic_store_n(progress, (error << 16) | (passed << 8) | (step << 2) | result, __ATOMIC_RELEASE);
}

static void start_usb_reporter(void)
{
    int fd = -1;

    progress = mmap(NULL, sizeof(*progress), PROT_READ | PROT_WRITE, MAP_SHARED | MAP_ANONYMOUS, -1, 0);
    if (progress == MAP_FAILED) {
        progress = NULL;
        return;
    }
    if (fork() != 0)
        return;
    for (;;) {
        unsigned snapshot = __atomic_load_n(progress, __ATOMIC_ACQUIRE);
        char line[144];
        int bytes = snprintf(line, sizeof(line), "READOM-PW4-DIAG v1 status=%s stage=%s checks=%u errno=%u\n",
                             outcomes[snapshot & 3], stages[(snapshot >> 2) & 63], (snapshot >> 8) & 255, snapshot >> 16);

        if (fd < 0)
            fd = open("/dev/ttyGS0", O_WRONLY | O_NONBLOCK | O_NOCTTY | O_CLOEXEC);
        if (fd >= 0 && write(fd, line, bytes) < 0 && errno != EAGAIN && errno != EINTR) {
            close(fd);
            fd = -1;
        }
        sleep(1);
    }
}
#else
static void publish(enum outcome result, unsigned error) { (void)result; (void)error; }
static void start_usb_reporter(void) { }
#endif

static void begin(const char *next, unsigned pulses)
{
    stage = next;
    target = "-";
    failure_pulses = pulses;
    if (!ipc_failed)
        publish(RUNNING, 0);
    if (display_pipe >= 0)
        notify_display(RUNNING, 0);
#ifdef PW4_FILE_RESULTS
    else if (log_fd >= 0)
        report("STEP", 0);
#endif
    errno = 0;
}

static int read_level(const char *path)
{
    FILE *stream = fopen(path, "r");
    int level = -1;

    if (stream) {
        if (fscanf(stream, "%d", &level) != 1)
            level = -1;
        fclose(stream);
    }
    return level;
}

static int set_level(int level)
{
    char message[12];
    int fd, bytes, result;

    bytes = snprintf(message, sizeof(message), "%d\n", level);
    fd = open(brightness, O_WRONLY | O_CLOEXEC);
    if (fd < 0)
        return 0;
    result = write(fd, message, bytes) == bytes;
    close(fd);
    return result;
}

static void idle(void)
{
    for (;;)
        pause();
}

static void finish(void)
{
#ifdef PW4_FILE_RESULTS
    capture_kernel_log();
    close_file_log();
#endif
#ifndef PW4_USB_RESULTS
    sleep(15);
    reboot(RB_AUTOBOOT);
#endif
    idle();
}

static void report(const char *status, int error)
{
    char line[144];
    int fd, bytes;

    bytes = snprintf(line, sizeof(line), "<5>READOM PW4 PANEL %s stage=%s target=%s errno=%d checks=%u\n",
                     status, stage, target, error, passed);
    if (bytes <= 3 || bytes >= (int)sizeof(line))
        return;
    fputs(line + 3, stdout);
#ifdef PW4_FILE_RESULTS
    write_file_log(line + 3, bytes - 3);
#endif
    fd = open("/dev/kmsg", O_WRONLY | O_CLOEXEC | O_NONBLOCK);
    if (fd >= 0) {
        write(fd, line, bytes);
        close(fd);
    }
}

static void signal_failure(unsigned rounds)
{
    int original = read_level(brightness);

    if (original >= 0 && original <= 2047) {
        for (unsigned round = 0; round < rounds; ++round) {
            if (!set_level(64))
                break;
            sleep(4);
            for (unsigned pulse = 0; pulse < failure_pulses; ++pulse) {
                if (!set_level(1024))
                    goto restore;
                usleep(500000);
                if (!set_level(64))
                    goto restore;
                usleep(500000);
            }
        }
restore:
        set_level(original);
    }
}

#ifdef PW4_FILE_RESULTS
/* Short flashes before one long bright pulse encode the last completed
 * file-log stage. The long pulse is the end marker, so the code can be read
 * without distinguishing groups or counting a pause. */
static void signal_file_log_failure(unsigned stage)
{
    int original = read_level(brightness);

    if (original < 0 || original > 2047)
        return;
    set_level(64);
    sleep(2);
    for (unsigned i = 0; i < stage; ++i) {
        set_level(1024);
        usleep(700000);
        set_level(64);
        usleep(500000);
    }
    sleep(2);
    set_level(1024);
    sleep(3);
    set_level(original);
}
#endif

static void fail(void)
{
    int error = errno;

    if (!ipc_failed)
        publish(FAILED, error);
    report("FAIL", error);
    if (PW4_STORAGE_ONLY) {
        finish();
        return;
    }
#ifdef PW4_FILE_RESULTS
    if (file_log_failed)
        signal_file_log_failure(failure_pulses);
    else
#endif
    signal_failure(1);
    finish();
}

static void note_ipc_failure(void)
{
    int error = errno;

    report("FAIL", error);
    if (!ipc_failed) {
        publish(FAILED, error);
        ipc_failed = 1;
        signal_failure(1);
    }
}

static void report_binder_init(void)
{
    static char messages[262145];
    int error = errno, result;
    int bytes = klogctl(3, messages, sizeof(messages) - 1);

    if (bytes > 0) {
        messages[bytes] = '\0';
        const char *line = strstr(messages, "initcall binder_init+");

        if (line && sscanf(line, "initcall binder_init+%*s returned %d", &result) == 1)
            report("BINDER_INIT", result < 0 ? -result : result);
    }
    errno = error;
}

static int frontlight_ok(void)
{
    int original = read_level(brightness), accepted, restored;
    int high = original == 1024 ? 1536 : 1024;

    if (read_level("/sys/class/backlight/bl/max_brightness") != 2047 || original < 0 || original > 2047)
        return 0;
    /* Signal entry to the RAM userspace independently of EPDC and USB. */
    accepted = set_level(high) && read_level(brightness) == high;
    if (accepted) {
        sleep(3);
        accepted = set_level(64) && read_level(brightness) == 64;
        if (accepted)
            sleep(2);
    }
    restored = set_level(original);
    return accepted && restored && read_level(brightness) == original;
}

static int lookup_proc_misc(const char *name, unsigned *device_minor)
{
    char line[128], entry[32];
    unsigned number;
    int matches = 0;
    FILE *stream = fopen("/proc/misc", "r");

    if (!stream)
        return -1;
    while (fgets(line, sizeof(line), stream)) {
        if (sscanf(line, "%u %31s", &number, entry) == 2 && !strcmp(entry, name)) {
            *device_minor = number;
            ++matches;
        }
    }
    int error = ferror(stream) ? EIO : matches > 1 ? EPROTO : matches == 0 ? ENODEV : 0;
    fclose(stream);
    if (error) {
        errno = error;
        return -1;
    }
    return 0;
}

static int open_misc_device(const char *name, const char *registration_stage, unsigned registration_pulses,
                            const char *node_stage, unsigned node_pulses, dev_t *identity)
{
    char sysfs[64], path[32], newline;
    unsigned device_major = 10, device_minor = 255;
    struct stat info;
    FILE *stream;
    dev_t number;
    int fd, error;

    begin(registration_stage, registration_pulses);
    target = name;
    snprintf(sysfs, sizeof(sysfs), "/sys/class/misc/%s/dev", name);
    stream = fopen(sysfs, "r");
    if (stream) {
        int fields = fscanf(stream, "%u:%u%c", &device_major, &device_minor, &newline);

        fclose(stream);
        if (fields != 3 || newline != '\n') {
            errno = EPROTO;
            return -1;
        }
    } else if (errno != ENOENT || lookup_proc_misc(name, &device_minor)) {
        return -1;
    }
    if (device_major != 10 || device_minor >= 255) {
        errno = EPROTO;
        return -1;
    }
    number = makedev(device_major, device_minor);
    begin(node_stage, node_pulses);
    target = name;
    snprintf(path, sizeof(path), "/dev/%s", name);
    fd = open(path, O_RDWR | O_CLOEXEC | O_NOFOLLOW);
    if (fd < 0 && errno == ENOENT) {
        /* The kernel registration supplies the device number when devtmpfs
         * has not created the corresponding node in this RAM filesystem. */
        if (mknod(path, S_IFCHR | 0600, number) && errno != EEXIST)
            return -1;
        fd = open(path, O_RDWR | O_CLOEXEC | O_NOFOLLOW);
    }
    if (fd < 0)
        return -1;
    error = 0;
    if (fstat(fd, &info))
        error = errno;
    else if (!S_ISCHR(info.st_mode) || info.st_rdev != number)
        error = ENODEV;
    if (error) {
        close(fd);
        errno = error;
        return -1;
    }
    if (identity)
        *identity = number;
    return fd;
}

static int binder_ok(void)
{
    const char *names[] = {"binder", "hwbinder", "vndbinder"};
    int descriptors[3], count = 0, checked = 0;
    dev_t hardware[3];

    for (int i = 0; i < 3; ++i) {
        struct binder_version version;
        int fd;

        fd = open_misc_device(names[i], "binder_registration", 2, "binder_node", 3, &hardware[i]);
        if (fd < 0)
            break;
        descriptors[count++] = fd;
        begin("binder", 4);
        target = names[i];
        if (ioctl(fd, BINDER_VERSION, &version))
            break;
        if (version.protocol_version != 7) {
            errno = EPROTO;
            break;
        }
        if (ioctl(fd, BINDER_SET_CONTEXT_MGR, 0))
            break;
        ++checked;
    }
    int error = errno;
    for (int i = 0; i < count; ++i)
        close(descriptors[i]);
    if (checked == 3 && (hardware[0] == hardware[1] || hardware[1] == hardware[2] || hardware[0] == hardware[2])) {
        errno = EPROTO;
        return 0;
    }
    errno = error;
    return checked == 3;
}

static int ashmem_ok(void)
{
    static const char sample[] = "Readom";
    const size_t size = 4096;
    char *memory, *peer;
    int fd, error, result;

    fd = open_misc_device("ashmem", "ashmem_node", 5, "ashmem_node", 5, NULL);
    if (fd < 0)
        return 0;
    if (ioctl(fd, ASHMEM_SET_SIZE, (unsigned long)size)) {
        error = errno;
        close(fd);
        errno = error;
        return 0;
    }
    begin("ashmem", 5);
    target = "ashmem";
    memory = mmap(NULL, size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    if (memory == MAP_FAILED) {
        error = errno;
        close(fd);
        errno = error;
        return 0;
    }
    peer = mmap(NULL, size, PROT_READ, MAP_SHARED, fd, 0);
    error = errno;
    close(fd);
    if (peer == MAP_FAILED) {
        munmap(memory, size);
        errno = error;
        return 0;
    }
    memcpy(memory, sample, sizeof(sample));
    result = !memcmp(peer, sample, sizeof(sample));
    munmap(peer, size);
    munmap(memory, size);
    if (!result)
        errno = EIO;
    return result;
}

static int hardware_update_complete(int fd, uint32_t marker)
{
    uint32_t completed[MAX_NUM_PENDING_UPDATES] = { 0 };

    /* The ordinary wait also succeeds when the driver drops a marker.
     * This list is populated by the controller's completion interrupt. */
    for (int attempt = 0; attempt < 2; ++attempt) {
        int bytes = ioctl(fd, MXCFB_WAIT_FOR_ANY_UPDATE_COMPLETE, completed);

        if (bytes < 0)
            return 0;
        if ((unsigned)bytes > sizeof(completed) || (unsigned)bytes % sizeof(completed[0])) {
            errno = EPROTO;
            return 0;
        }
        for (unsigned i = 0; i < (unsigned)bytes / sizeof(completed[0]); ++i)
            if (completed[i] == marker)
                return 1;
        completed[0] = 0;
    }
    errno = EIO;
    return 0;
}

static int paint_graded_bars(void)
{
    const unsigned width = 768, height = 256;
    struct fb_var_screeninfo screen = { 0 };
    struct fb_fix_screeninfo fixed = { 0 };
    struct mxcfb_readom_info info = { 0 };
    struct mxcfb_update_data update = { 0 };
    struct mxcfb_update_marker_data marker = { .update_marker = 42 };
    unsigned left, top;
    uint8_t *pixels;
    int fd;

    begin("fb_open", 7);
    fd = open("/dev/fb0", O_RDWR | O_CLOEXEC);
    if (fd < 0)
        return 0;
    begin("fb_mode", 7);
    if (ioctl(fd, FBIOGET_VSCREENINFO, &screen) || ioctl(fd, FBIOGET_FSCREENINFO, &fixed))
        return 0;
    if (strncmp(fixed.id, "mxc_epdc_fb", sizeof(fixed.id)))
        return 0;
    if (screen.rotate != FB_ROTATE_CCW || screen.bits_per_pixel != 8 || screen.grayscale != GRAYSCALE_8BIT) {
        screen.rotate = FB_ROTATE_CCW;
        screen.bits_per_pixel = 8;
        screen.grayscale = GRAYSCALE_8BIT;
        screen.activate = FB_ACTIVATE_NOW | FB_ACTIVATE_FORCE;
        if (ioctl(fd, FBIOPUT_VSCREENINFO, &screen) ||
            ioctl(fd, FBIOGET_VSCREENINFO, &screen) || ioctl(fd, FBIOGET_FSCREENINFO, &fixed))
            return 0;
    }
    begin("fb_geometry", 7);
    if (screen.xres != 1072 || screen.yres != 1448 || screen.bits_per_pixel != 8 ||
        screen.grayscale != GRAYSCALE_8BIT || screen.rotate != FB_ROTATE_CCW ||
        (uint64_t)screen.xoffset + screen.xres > fixed.line_length ||
        ((uint64_t)screen.yoffset + screen.yres) * fixed.line_length > fixed.smem_len)
        return 0;
    begin("epdc_ready", 7);
    if (ioctl(fd, MXCFB_GET_READOM_INFO, &info) ||
        info.version != 2 || info.size != sizeof(info) || info.flags != 3 || info.mode_version != 0x41 ||
        info.xres != screen.xres || info.yres != screen.yres || info.rotate != screen.rotate ||
        info.gc16_mode != WAVEFORM_MODE_GC16 || info.gc16_mode >= info.mode_count ||
        info.temperature_auto != TEMP_USE_AUTO)
        return 0;

    passed |= PANEL_READY;
    begin("fb_map", 8);
    pixels = mmap(NULL, fixed.smem_len, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    if (pixels == MAP_FAILED)
        return 0;
    left = (screen.xres - width) / 2;
    top = (screen.yres - height) / 2;
    for (unsigned y = 0; y < height; ++y) {
        uint8_t *row = pixels + (top + screen.yoffset + y) * fixed.line_length + screen.xoffset + left;

        for (unsigned bar = 0; bar < 4; ++bar)
            memset(row + bar * (width / 4), bar * 85, width / 4);
    }
    update.update_region = (struct mxcfb_rect){ .top = top, .left = left, .width = width, .height = height };
    update.waveform_mode = update.hist_bw_waveform_mode = update.hist_gray_waveform_mode = info.gc16_mode;
    update.update_mode = UPDATE_MODE_FULL;
    update.update_marker = marker.update_marker;
    update.temp = info.temperature_auto;
    begin("epdc_send", 8);
    if (ioctl(fd, MXCFB_SEND_UPDATE, &update))
        return 0;
    begin("epdc_wait", 8);
    int success = ioctl(fd, MXCFB_WAIT_FOR_UPDATE_COMPLETE, &marker) >= 0 &&
                  hardware_update_complete(fd, update.update_marker);
    int error = errno;
    munmap(pixels, fixed.smem_len);
    close(fd);
    errno = error;
    return success;
}

static int load_ram_module(const char *path, const char *parameters)
{
    int fd = open(path, O_RDONLY | O_CLOEXEC);

    if (fd < 0)
        return 0;
    int result = syscall(SYS_finit_module, fd, parameters, 0) == 0;
    int error = errno;
    close(fd);
    errno = error;
    return result;
}

static int load_and_test_panel(void)
{
    if (!load_ram_module("/mxc_epdc_v2_fb.ko", "readom_panel_sha256=" PW4_WAVEFORM_SHA) ||
        !paint_graded_bars())
        return 0;
    passed |= PANEL_REFRESH;
    return 1;
}

static int64_t monotonic_ms(void)
{
    struct timespec current;

    if (clock_gettime(CLOCK_MONOTONIC, &current))
        return -1;
    return (int64_t)current.tv_sec * 1000 + current.tv_nsec / 1000000;
}

static int run_probe(int (*probe)(void), int timeout_ms)
{
    int fds[2], error = EIO;
    enum outcome outcome = FAILED;
    pid_t worker;

    const int64_t started = monotonic_ms();
    if (started < 0 || pipe2(fds, O_CLOEXEC))
        return 0;
    worker = fork();
    if (worker < 0) {
        error = errno;
        close(fds[0]);
        close(fds[1]);
        errno = error;
        return 0;
    }
    if (worker == 0) {
        close(fds[0]);
        display_pipe = fds[1];
        int success = probe();

        notify_display(success ? PASSED : FAILED, success ? 0 : errno);
        _exit(success ? 0 : 1);
    }
    close(fds[1]);
    for (;;) {
        struct pollfd input = { .fd = fds[0], .events = POLLIN };
        struct display_notice notice;
        const int64_t now = monotonic_ms();
        const int64_t remaining = started + timeout_ms - now;
        int ready;
        ssize_t bytes;

        if (now < 0 || remaining <= 0) {
            error = now < 0 ? errno : ETIMEDOUT;
            break;
        }
        ready = poll(&input, 1, (int)remaining);
        if (ready < 0 && errno == EINTR)
            continue;
        if (ready <= 0) {
            error = ready == 0 ? ETIMEDOUT : errno;
            break;
        }
        bytes = read(fds[0], &notice, sizeof(notice));
        if (bytes < 0 && errno == EINTR)
            continue;
        if (bytes != (ssize_t)sizeof(notice))
            break;
        /* Only this forked worker writes the pipe, so both processes share
         * the addresses of the static stage names. */
        stage = notice.stage;
        failure_pulses = notice.pulses;
        passed = notice.checks;
#ifdef PW4_FILE_RESULTS
        if (notice.result == RUNNING)
            report("STEP", 0);
#endif
        if (notice.result != RUNNING) {
            outcome = notice.result;
            error = notice.error;
            break;
        }
    }
    close(fds[0]);
    if (error) {
        kill(worker, SIGKILL);
        waitpid(worker, NULL, WNOHANG);
    } else {
        while (waitpid(worker, NULL, 0) < 0 && errno == EINTR) { }
    }
    errno = error;
    return outcome == PASSED;
}

#ifdef PW4_FILE_RESULTS
static int load_native_mmc(void)
{
    return load_ram_module("/sdhci-esdhc-imx.ko", "");
}
#endif

static void signal_display_complete(void)
{
    int original = read_level(brightness);

    if (original < 0 || original > 2047)
        return;
    for (int pulse = 0; pulse < 2; ++pulse) {
        if (!set_level(64))
            break;
        sleep(1);
        if (!set_level(1024))
            break;
        sleep(2);
    }
    set_level(original);
}

int main(void)
{
    setvbuf(stdout, NULL, _IONBF, 0);
    puts("READOM PW4 PANEL INIT");
    begin("mounts", 1);
    if (getpid() != 1 || mount("sysfs", "/sys", "sysfs", 0, NULL) ||
        mount("devtmpfs", "/dev", "devtmpfs", 0, NULL))
        fail();
    start_usb_reporter();
    if (mount("proc", "/proc", "proc", 0, NULL))
        fail();
#ifndef PW4_FILE_RESULTS
    if (access("/proc/partitions", F_OK) == 0) {
        errno = EPERM;
        fail();
    }
    if (errno != ENOENT)
        fail();
#endif
    int frontlight_error = 0;
    if (!PW4_STORAGE_ONLY) {
        begin("frontlight", 1);
        if (frontlight_ok())
            passed |= FRONTLIGHT;
        frontlight_error = errno ? errno : EIO;
    }
#ifdef PW4_FILE_RESULTS
    begin("mmc_module", 2);
    if (!run_probe(load_native_mmc, 10000))
        fail();
    begin("file_log", 1);
    if (!start_file_log()) {
        file_log_failed = 1;
        failure_pulses = file_log_stage ? file_log_stage : 1;
        fail();
    }
    report("START", 0);
    capture_kernel_log();
    if (PW4_STORAGE_ONLY) {
        begin("storage_complete", 0);
        report("PASS", 0);
        finish();
        return 0;
    }
#endif
    if (!(passed & FRONTLIGHT)) {
        begin("frontlight", 1);
        errno = frontlight_error;
        fail();
    }
    if (binder_ok()) {
        passed |= BINDER;
    } else {
        report_binder_init();
        note_ipc_failure();
    }
    if (ashmem_ok())
        passed |= ASHMEM;
    else
        note_ipc_failure();
    begin("epdc_module", 6);
    if (!run_probe(load_and_test_panel, 40000))
        fail();
    signal_display_complete();
    stage = "complete";
    target = "-";
    if (ipc_failed) {
        report("DISPLAY", 0);
    } else {
        publish(PASSED, 0);
        report("PASS", 0);
    }
    finish();
}
