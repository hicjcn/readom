/* SPDX-License-Identifier: MIT */
#define _GNU_SOURCE
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mount.h>
#include <sys/reboot.h>
#include <sys/stat.h>
#include <sys/utsname.h>
#include <sys/wait.h>
#include <unistd.h>
#include <binder.h>

static void stop_guest(void)
{
    fflush(NULL);
    reboot(RB_AUTOBOOT);
    for (;;)
        pause();
}

static void require(int condition, const char *name)
{
    if (!condition) {
        fprintf(stderr, "PW4_BINDER_FAIL %s\n", name);
        stop_guest();
    }
}

int main(void)
{
    const char *paths[] = {"/dev/binder", "/dev/vndbinder", "/dev/hwbinder"};
    dev_t identifiers[3];
    int descriptors[3], status;
    unsigned int i, previous;
    struct utsname kernel;
    pid_t child;

    setvbuf(stdout, NULL, _IONBF, 0);
    require(getpid() == 1 && !uname(&kernel) && strstr(kernel.release, "-pw4-binder-smoke"), "kernel identity");
    require(!mount("proc", "/proc", "proc", 0, NULL), "mount proc");
    require(!mount("devtmpfs", "/dev", "devtmpfs", 0, NULL), "mount devtmpfs");
    require(!mount("tmpfs", "/tmp", "tmpfs", 0, NULL), "mount tmpfs");

    for (i = 0; i < 3; ++i) {
        struct binder_version version;
        struct stat info;

        descriptors[i] = open(paths[i], O_RDWR | O_CLOEXEC);
        require(descriptors[i] >= 0, paths[i]);
        require(!fstat(descriptors[i], &info) && S_ISCHR(info.st_mode), "character device");
        identifiers[i] = info.st_rdev;
        for (previous = 0; previous < i; ++previous)
            require(identifiers[previous] != identifiers[i], "unique device numbers");
        require(!ioctl(descriptors[i], BINDER_VERSION, &version) && version.protocol_version == 7, "Binder ABI 7");
    }
    close(descriptors[2]);
    /* Keep these two managers registered while the existing SG smoke program
     * installs its own context manager and exchanges messages on hwbinder. */
    require(!ioctl(descriptors[0], BINDER_SET_CONTEXT_MGR, 0), "framework context manager");
    require(!ioctl(descriptors[1], BINDER_SET_CONTEXT_MGR, 0), "vendor context manager");

    child = fork();
    require(child >= 0, "fork valid SG test");
    if (child == 0) {
        execl("/binder-sg-smoke", "binder-sg-smoke", "--run-isolated", (char *)NULL);
        _exit(127);
    }
    require(waitpid(child, &status, 0) == child && WIFEXITED(status) && WEXITSTATUS(status) == 0, "SG transaction round trip");
    puts("PW4_BINDER_PASS nodes=3 protocol=7 independent_managers=3 sg_roundtrip=1");
    stop_guest();
}
