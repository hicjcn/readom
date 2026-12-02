/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef READOM_PW4_RAM_FILE_LOG_H
#define READOM_PW4_RAM_FILE_LOG_H

#include <linux/fs.h>
#include <linux/loop.h>
#include "log-token.h"

static const char log_mount[] = "/readom-user";
static const char log_dir[] = "/readom-user/readom-pw4-runtime";
static const char fat_options[] = "codepage=437,iocharset=iso8859-1,errors=remount-ro";
static const unsigned long log_mount_flags = MS_NOSUID | MS_NODEV | MS_NOEXEC;
static int log_fd = -1;
static int file_log_stage;

static int read_number(const char *path, unsigned long long *number)
{
    FILE *stream = fopen(path, "r");
    char end;
    int fields;

    if (!stream)
        return 0;
    fields = fscanf(stream, "%llu%c", number, &end);
    fclose(stream);
    return fields == 2 && end == '\n';
}

static int open_user_partition(void)
{
    const unsigned long long sectors = 12763069;
    char attr[72], name[32];
    int found = -1;

    for (unsigned index = 0; index < 4; ++index) {
        unsigned long long start, size, bytes;
        unsigned major_no, minor_no;
        struct stat info;
        FILE *stream;
        int fd, fields;

        snprintf(attr, sizeof(attr), "/sys/class/block/mmcblk%up10/start", index);
        if (!read_number(attr, &start) || start != 2179072)
            continue;
        snprintf(attr, sizeof(attr), "/sys/class/block/mmcblk%up10/size", index);
        if (!read_number(attr, &size) || size != sectors)
            continue;
        snprintf(attr, sizeof(attr), "/sys/class/block/mmcblk%up10/dev", index);
        stream = fopen(attr, "r");
        if (!stream)
            continue;
        fields = fscanf(stream, "%u:%u", &major_no, &minor_no);
        fclose(stream);
        /* Mainline MMC is major 179, but Amazon's 5.15.1.1 kernel assigns
         * this eMMC major 254 (measured in /proc/partitions). Accept both;
         * st_rdev below still ties the node to the device sysfs names. */
        if (fields != 2 || (major_no != 179 && major_no != 254) || minor_no >= (1u << 20))
            continue;
        snprintf(name, sizeof(name), "/dev/mmcblk%up10", index);
        fd = open(name, O_RDWR | O_CLOEXEC | O_NOFOLLOW);
        if (fd < 0)
            continue;
        if (fstat(fd, &info) || !S_ISBLK(info.st_mode) || info.st_rdev != makedev(major_no, minor_no) ||
            ioctl(fd, BLKGETSIZE64, &bytes) || bytes != sectors * 512) {
            close(fd);
            continue;
        }
        if (found >= 0) {
            close(fd);
            close(found);
            errno = EEXIST;
            return -1;
        }
        found = fd;
    }
    if (found < 0)
        errno = ENODEV;
    return found;
}

static int read_log_token(int directory, char token[13])
{
    char line[14];
    int fd = openat(directory, "armed.txt", O_RDONLY | O_CLOEXEC | O_NOFOLLOW);
    struct stat info;
    ssize_t bytes = -1;

    if (fd < 0)
        return 0;
    if (!fstat(fd, &info) && S_ISREG(info.st_mode) && info.st_size == 13)
        bytes = read(fd, line, sizeof(line));
    close(fd);
    return bytes >= 0 && pw4_parse_log_token(line, (size_t)bytes, token);
}

static int start_file_log(void)
{
    struct loop_info64 settings = { .lo_offset = 8192, .lo_flags = LO_FLAGS_AUTOCLEAR };
    struct stat loop_info;
    char token[13], filename[20];
    int partition = -1, loop = -1, directory = -1, assigned = 0, mounted = 0, error;

    file_log_stage = 1;
    /* The native host can finish probing before the card and its partitions
     * appear. Allow time for a ten-second SDHCI command timeout and recovery. */
    for (unsigned wait = 0; wait < 100; ++wait) {
        partition = open_user_partition();
        if (partition >= 0 || errno != ENODEV)
            break;
        usleep(250000);
    }
    if (partition < 0)
        goto out;
    file_log_stage = 2;
    loop = open("/dev/loop0", O_RDWR | O_CLOEXEC | O_NOFOLLOW);
    if (loop < 0 || fstat(loop, &loop_info))
        goto out;
    if (!S_ISBLK(loop_info.st_mode) || loop_info.st_rdev != makedev(7, 0)) {
        errno = ENODEV;
        goto out;
    }
    if (ioctl(loop, LOOP_SET_FD, partition))
        goto out;
    assigned = 1;
    file_log_stage = 3;
    if (ioctl(loop, LOOP_SET_STATUS64, &settings) ||
        mount("/dev/loop0", log_mount, "vfat", log_mount_flags | MS_RDONLY, fat_options))
        goto out;
    mounted = 1;
    file_log_stage = 4;
    directory = open(log_dir, O_RDONLY | O_DIRECTORY | O_CLOEXEC | O_NOFOLLOW);
    if (directory < 0)
        goto out;
    file_log_stage = 5;
    if (!read_log_token(directory, token)) {
        errno = EINVAL;
        goto out;
    }
    file_log_stage = 6;
    snprintf(filename, sizeof(filename), "%s.txt", token);
    if (!fstatat(directory, filename, &loop_info, AT_SYMLINK_NOFOLLOW)) {
        errno = EEXIST;
        goto out;
    }
    if (errno != ENOENT)
        goto out;
    file_log_stage = 7;
    if (mount(NULL, log_mount, NULL, MS_REMOUNT | log_mount_flags, fat_options))
        goto out;
    file_log_stage = 8;
    log_fd = openat(directory, filename, O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0600);
out:
    error = errno;
    if (directory >= 0)
        close(directory);
    if (log_fd < 0 && mounted)
        umount(log_mount);
    if (log_fd < 0 && assigned)
        ioctl(loop, LOOP_CLR_FD, 0);
    if (loop >= 0)
        close(loop);
    if (partition >= 0)
        close(partition);
    errno = error;
    return log_fd >= 0;
}

static void write_file_log(const char *data, size_t size)
{
    int error = errno;

    if (log_fd < 0)
        return;
    while (size) {
        ssize_t bytes = write(log_fd, data, size);

        if (bytes < 0 && errno == EINTR)
            continue;
        if (bytes <= 0)
            break;
        data += bytes;
        size -= bytes;
    }
    if (size || fsync(log_fd))
        fprintf(stderr, "READOM PW4 runtime log write failed: errno=%d\n", errno);
    errno = error;
}

static void capture_kernel_log(void)
{
    static char messages[262144];
    static const char header[] = "\n--- RAM kernel log ---\n";
    static const char footer[] = "\n--- End RAM kernel log ---\n";
    int error = errno;

    if (log_fd >= 0) {
        int bytes = klogctl(3, messages, sizeof(messages));

        if (bytes > 0) {
            write_file_log(header, sizeof(header) - 1);
            write_file_log(messages, bytes);
            write_file_log(footer, sizeof(footer) - 1);
        }
    }
    errno = error;
}

static void close_file_log(void)
{
    if (log_fd >= 0) {
        syncfs(log_fd);
        close(log_fd);
        log_fd = -1;
        umount(log_mount);
    }
}

#endif
