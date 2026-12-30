/* What this kernel lets an ordinary program do, one step at a time (#520).
 * It reports each and goes on: a refusal is an answer and not a failure. */
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <net/if.h>
#include <sched.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mount.h>
#include <sys/prctl.h>
#include <sys/socket.h>
#include <sys/syscall.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

static int said(const char* what, long r) {
    if(r < 0) printf("  %-44s refused: %s\n", what, strerror(errno));
    else      printf("  %-44s works\n", what);
    fflush(stdout);
    return r >= 0;
}

static int put(const char* path, const char* text) {
    int fd = open(path, O_WRONLY), r;
    if(fd < 0) return -1;
    r = (int)write(fd, text, strlen(text));
    { int e = errno; close(fd); errno = e; }
    return r;
}

static void label(void) {
    char b[256];
    int fd = open("/proc/self/attr/current", O_RDONLY);
    ssize_t n = fd < 0 ? -1 : read(fd, b, sizeof b - 1);
    if(fd >= 0) close(fd);
    if(n < 0) { printf("  label: cannot be read: %s\n", strerror(errno)); return; }
    b[n] = 0;
    if(n && b[n - 1] == '\n') b[n - 1] = 0;
    printf("  label: %s\n", b);
    fflush(stdout);
}

/* All that a sandbox of our own would need, with no other program's help. */
static void raw(void) {
    char map[64];
    int uid = (int)getuid(), gid = (int)getgid(), s;
    struct ifreq r;

    label();
    if(!said("a user namespace", unshare(CLONE_NEWUSER))) return;
    label();
    said("  setgroups deny", put("/proc/self/setgroups", "deny"));
    snprintf(map, sizeof map, "%d %d 1", uid, uid);
    said("  uid_map", put("/proc/self/uid_map", map));
    snprintf(map, sizeof map, "%d %d 1", gid, gid);
    said("  gid_map", put("/proc/self/gid_map", map));

    if(said("  a mount namespace", unshare(CLONE_NEWNS))) {
        said("    make / private", mount("none", "/", 0, MS_REC | MS_PRIVATE, 0));
        said("    a tmpfs on /mnt", mount("tmpfs", "/mnt", "tmpfs", 0, 0));
        said("    /dev/null over /etc/hostname", mount("/dev/null", "/etc/hostname", 0, MS_BIND, 0));
        said("    / bound on itself", mount("/", "/", 0, MS_BIND | MS_REC, 0));
    }
    if(said("  a network namespace", unshare(CLONE_NEWNET))) {
        memset(&r, 0, sizeof r);
        strcpy(r.ifr_name, "lo");
        r.ifr_flags = IFF_UP;
        s = socket(AF_INET, SOCK_DGRAM, 0);
        said("    its loopback up", s < 0 ? -1 : ioctl(s, SIOCSIFFLAGS, &r));
    }
    said("  an ipc namespace", unshare(CLONE_NEWIPC));
    said("  a pid namespace", unshare(CLONE_NEWPID));
}

static void quick(void) {
    struct timespec a, b;
    int i, st, ok = 0;
    clock_gettime(CLOCK_MONOTONIC, &a);
    for(i = 0; i < 100; i++) {
        pid_t p = fork();
        if(!p) _exit(unshare(CLONE_NEWUSER | CLONE_NEWNS | CLONE_NEWNET | CLONE_NEWIPC | CLONE_NEWPID) < 0);
        if(p > 0 && waitpid(p, &st, 0) == p && st == 0) ok++;
    }
    clock_gettime(CLOCK_MONOTONIC, &b);
    printf("  %d of 100 sets of namespaces, %.2f ms each\n", ok,
           ((double)(b.tv_sec - a.tv_sec) * 1e3 + (double)(b.tv_nsec - a.tv_nsec) / 1e6) / 100);
}

int main(int argc, char** argv) {
    const char* what = argc > 1 ? argv[1] : "";

    if(!strcmp(what, "raw"))   { raw(); return 0; }
    if(!strcmp(what, "label")) { label(); return 0; }
    if(!strcmp(what, "quick")) { quick(); return 0; }

    /* Start another, as juanaco would, to see what label that one gets. */
    if(!strcmp(what, "run") && argc > 2) { execvp(argv[2], argv + 2); perror(argv[2]); return 127; }

    /* The same, with a session keyring that nobody has put anything in. */
    if(!strcmp(what, "apart") && argc > 2) {
        if(syscall(SYS_keyctl, 1L, NULL) < 0) perror("a session keyring of its own");
        execvp(argv[2], argv + 2); perror(argv[2]); return 127;
    }

    if(!strcmp(what, "landlock")) {
        long v = syscall(SYS_landlock_create_ruleset, NULL, (size_t)0, 1u);
        if(v < 0) printf("  landlock: none: %s\n", strerror(errno));
        else      printf("  landlock: ABI %ld\n", v);
        return 0;
    }

    /* A key in the kernel's keyrings, which no namespace may be in the way of.
     * -3 is the session's and -4 the user's. */
    if(!strcmp(what, "plant")) {
        said("a key in the session's keyring", syscall(SYS_add_key, "user", "probe-session", "x", (size_t)1, -3L));
        said("a key in the user's keyring", syscall(SYS_add_key, "user", "probe-user", "x", (size_t)1, -4L));
        return 0;
    }
    if(!strcmp(what, "keys")) {
        said("find the key in the session's keyring", syscall(SYS_keyctl, 10L, -3L, "user", "probe-session", 0L));
        said("find the key in the user's keyring", syscall(SYS_keyctl, 10L, -4L, "user", "probe-user", 0L));
        return 0;
    }

    fprintf(stderr, "steps raw|label|quick|landlock|plant|keys|run PROGRAM|apart PROGRAM...\n");
    return 2;
}
