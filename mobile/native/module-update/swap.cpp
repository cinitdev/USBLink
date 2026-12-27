#include <cerrno>
#include <cstdio>
#include <cstring>
#include <cstdlib>
#include <dirent.h>
#include <fcntl.h>
#include <initializer_list>
#include <poll.h>
#include <sched.h>
#include <signal.h>
#include <sys/inotify.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

static constexpr char live[] = "/data/adb/modules/usblink-mobile";
static constexpr char finalizer[] = "/data/adb/modules/usblink-mobile/bin/hot-update.sh";
static constexpr char supervisor[] = "/data/adb/modules/usblink-mobile/bin/supervise.sh";
static constexpr char daemonLock[] = "/data/adb/usblink/daemon.lock";

// FileChannel.tryLock uses a POSIX record lock, not the flock used by the
// supervisor scripts. A missing PID file does not prove that it was released.
static int daemonOwner() {
    int fd = open(daemonLock, O_RDWR | O_NOFOLLOW | O_CLOEXEC);
    if (fd < 0) {
        if (errno != ENOENT) return 1;
        puts("0");
        return 0;
    }
    struct stat meta{};
    struct flock query{};
    query.l_type = F_WRLCK;
    query.l_whence = SEEK_SET;
    bool valid = !fstat(fd, &meta) && S_ISREG(meta.st_mode) && meta.st_uid == 0 &&
                 !fcntl(fd, F_GETLK, &query);
    close(fd);
    if (!valid || (query.l_type != F_UNLCK && query.l_pid <= 1)) return 1;
    printf("%d\n", query.l_type == F_UNLCK ? 0 : query.l_pid);
    return 0;
}

// A shell pipeline per process can take tens of seconds on a busy phone.
// Inspect the same module identities in one pass, never signal a process here.
static bool workerOrUnknown(int proc, const char* entry) {
    int dir = openat(proc, entry, O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    if (dir < 0) return errno != ENOENT;
    int fd = openat(dir, "cmdline", O_RDONLY | O_CLOEXEC);
    char args[8192];
    ssize_t n = fd < 0 ? -1 : read(fd, args, sizeof(args));
    int error = errno;
    if (fd >= 0) close(fd);
    char exe[4096];
    ssize_t len = n > 0 ? readlinkat(dir, "exe", exe, sizeof(exe)-1) : 0;
    int linkError = errno;
    close(dir);
    if (n < 0) return error != ENOENT && error != ESRCH;
    if (n == 0) return false;
    if (len < 0) return linkError != ENOENT && linkError != ESRCH;
    exe[len] = 0;
    for (const char* suffix : {"/bin/usblink-net", "/bin/usblink-vnt", "/bin/easytier-core"}) {
        char path[sizeof(live)+32];
        snprintf(path, sizeof(path), "%s%s", live, suffix);
        if (!strncmp(exe, path, strlen(path))) {
            const char* tail = exe + strlen(path);
            if (!*tail || !strcmp(tail, " (deleted)")) return true;
        }
    }
    for (ssize_t i = 0; i < n;) {
        const auto size = strnlen(args+i, n-i);
        if (size == size_t(n-i)) break;
        if (!strcmp(args+i, "usblink-mobile") || !strcmp(args+i, "--nice-name=usblink-mobile") ||
            !strcmp(args+i, supervisor) || !strcmp(args+i, "/data/adb/modules/usblink-mobile/bin/mesh-run.sh"))
            return true;
        i += size + 1;
    }
    return false;
}

static int workersAbsent() {
    DIR* proc = opendir("/proc");
    if (!proc) return 1;
    int result = 1;
    for (;;) {
        errno = 0;
        dirent* entry = readdir(proc);
        if (!entry) { result = errno ? 1 : 0; break; }
        if (entry->d_name[0] >= '0' && entry->d_name[0] <= '9' &&
            workerOrUnknown(dirfd(proc), entry->d_name)) break;
    }
    closedir(proc);
    return result;
}

static bool enterInitMountNamespace() {
    struct stat current{}, init{};
    if (stat("/proc/self/ns/mnt", &current) || stat("/proc/1/ns/mnt", &init)) return false;
    if (current.st_dev == init.st_dev && current.st_ino == init.st_ino) return true;
    int fd = open("/proc/1/ns/mnt", O_RDONLY | O_CLOEXEC);
    if (fd < 0) return false;
    bool joined = setns(fd, CLONE_NEWNS) == 0;
    close(fd);
    return joined;
}

static bool closeInheritedFiles(int keep) {
    DIR* files = opendir("/proc/self/fd");
    if (!files) return false;
    while (dirent* entry = readdir(files)) {
        char* end;
        long fd = strtol(entry->d_name, &end, 10);
        if (!*end && fd > STDERR_FILENO && fd != keep && fd != dirfd(files)) close(static_cast<int>(fd));
    }
    closedir(files);
    return true;
}

struct LaunchResult { pid_t pid; int error; };

static void launchFailed(int report, int error) {
    LaunchResult result{0, error ? error : EIO};
    const auto ignored = write(report, &result, sizeof(result));
    (void)ignored;
    _exit(1);
}

static int startService() {
    int report[2];
    if (pipe2(report, O_CLOEXEC)) return 3;
    pid_t first = fork();
    if (first < 0) return 4;
    if (first == 0) {
        close(report[0]);
        // A manager can signal its process group or close its WebUI pipes at
        // completion. The long-lived worker must own a separate session.
        if (setsid() < 0) launchFailed(report[1], errno);
        signal(SIGHUP, SIG_IGN);
        signal(SIGPIPE, SIG_IGN);
        for (int signalNumber : {SIGCHLD, SIGTERM, SIGINT, SIGQUIT}) signal(signalNumber, SIG_DFL);
        sigset_t signals;
        sigemptyset(&signals);
        if (sigprocmask(SIG_SETMASK, &signals, nullptr)) launchFailed(report[1], errno);
        pid_t worker = fork();
        if (worker < 0) launchFailed(report[1], errno);
        if (worker > 0) _exit(0);
        if (!enterInitMountNamespace() || chdir("/")) launchFailed(report[1], errno);
        struct stat module{}, script{};
        if (lstat(live, &module) || !S_ISDIR(module.st_mode) || module.st_uid != 0 ||
            lstat(supervisor, &script) || !S_ISREG(script.st_mode) || script.st_uid != 0) {
            launchFailed(report[1], EINVAL);
        }
        int null = open("/dev/null", O_RDWR | O_CLOEXEC);
        if (null < 0) launchFailed(report[1], errno);
        for (int fd : {STDIN_FILENO, STDOUT_FILENO, STDERR_FILENO}) {
            if (dup2(null, fd) < 0) launchFailed(report[1], errno);
        }
        if (!closeInheritedFiles(report[1])) launchFailed(report[1], errno);
        umask(0077);
        LaunchResult result{getpid(), 0};
        if (write(report[1], &result, sizeof(result)) != sizeof(result)) _exit(1);
        execl("/system/bin/sh", "sh", supervisor, live, nullptr);
        launchFailed(report[1], errno);
    }
    close(report[1]);
    int status;
    while (waitpid(first, &status, 0) < 0 && errno == EINTR) {}
    LaunchResult result{};
    ssize_t bytes;
    do { bytes = read(report[0], &result, sizeof(result)); } while (bytes < 0 && errno == EINTR);
    // EOF follows a successful exec. A failed exec reports its error before
    // closing the descriptor, so a successful fork alone cannot report success.
    LaunchResult execError{};
    ssize_t extra;
    do { extra = read(report[0], &execError, sizeof(execError)); } while (extra < 0 && errno == EINTR);
    close(report[0]);
    if (bytes != sizeof(result) || result.error || result.pid <= 1 || extra != 0) {
        int error = result.error ? result.error : execError.error;
        fprintf(stderr, "USBLink 独立后台启动失败（%d）。\n", error ? error : EIO);
        return 5;
    }
    printf("%d\n", result.pid);
    return 0;
}

// Only the short-lived "ksud module install" can finish a legacy install
// without a second marker. A WebUI host or persistent manager is not that process.
static bool isInstaller(pid_t pid) {
    char path[64], args[4096]{};
    snprintf(path, sizeof(path), "/proc/%d/cmdline", pid);
    int fd = open(path, O_RDONLY | O_CLOEXEC);
    if (fd < 0) return false;
    ssize_t size = read(fd, args, sizeof(args) - 1);
    close(fd);
    if (size <= 0) return false;
    const char* base = strrchr(args, '/');
    base = base ? base + 1 : args;
    if (strcmp(base, "ksud") && strcmp(base, "ksud-next")) return false;
    for (const char* arg = args; arg < args + size; arg += strlen(arg) + 1) {
        if (!strcmp(arg, "module") && arg + 7 < args + size && !strcmp(arg + 7, "install")) return true;
    }
    return false;
}

static long long monotonicMs() {
    timespec ts{};
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return static_cast<long long>(ts.tv_sec) * 1000 + ts.tv_nsec / 1000000;
}

static bool managerFinished(int notify, int installerFd, pid_t installer) {
    pollfd events[] = {{notify, POLLIN, 0}, {installerFd, POLLIN, 0}};
    const auto deadline = monotonicMs() + 20000;
    while (monotonicMs() < deadline) {
        int remaining = static_cast<int>(deadline - monotonicMs());
        int ready = poll(events, 2, remaining > 0 ? remaining : 0);
        if (ready < 0 && errno == EINTR) continue;
        if (ready <= 0) break;
        if (events[1].revents & POLLIN) return true;
        if (!(events[0].revents & POLLIN)) return false;
        alignas(inotify_event) char buffer[4096];
        ssize_t n = read(notify, buffer, sizeof(buffer));
        if (n <= 0) return false;
        for (ssize_t pos = 0; pos < n;) {
            auto* event = reinterpret_cast<const inotify_event*>(buffer + pos);
            if (event->mask & (IN_MOVE_SELF | IN_DELETE_SELF | IN_IGNORED | IN_Q_OVERFLOW)) return false;
            if (event->len && !strcmp(event->name, "update")) return true;
            pos += sizeof(*event) + event->len;
        }
    }
    // Older phone kernels may lack pidfd_open. An elapsed timeout alone never
    // authorizes cleanup; require the previously identified installer to be gone.
    return installer > 1 && kill(installer, 0) < 0 && errno == ESRCH;
}

static int watchKsu(const char* build, const char* generation, const char* parent) {
    if (strlen(build) != 32 || strspn(build, "0123456789abcdef") != 32 ||
        !*generation || strlen(generation) > 48 || generation[strspn(generation, "0123456789 ")] ||
        !*parent || parent[strspn(parent, "0123456789")]) return 2;
    int notify = inotify_init1(IN_CLOEXEC);
    if (notify < 0 || inotify_add_watch(notify, live, IN_CLOSE_WRITE | IN_MOVED_TO | IN_MOVE_SELF | IN_DELETE_SELF) < 0) return 3;
    pid_t installer = static_cast<pid_t>(strtol(parent, nullptr, 10));
    int installerFd = -1;
    if (installer <= 1 || !isInstaller(installer)) installer = -1;
#ifdef SYS_pidfd_open
    if (installer > 1) installerFd = static_cast<int>(syscall(SYS_pidfd_open, installer, 0));
#endif
    // The installer shell must return before ksud can write its final metadata.
    // Register the watch first and keep the install output pipe for the verdict.
    pid_t watcher = fork();
    if (watcher < 0) return 4;
    if (watcher > 0) return 0;
    if (setsid() < 0) _exit(1);
    signal(SIGHUP, SIG_IGN);
    signal(SIGPIPE, SIG_IGN);
    if (managerFinished(notify, installerFd, installer)) {
        execl("/system/bin/sh", "sh", finalizer, "finish-ksud", build, generation, nullptr);
    }
    fprintf(stderr, "USBLink 后台已更新，未确认 KernelSU 安装收尾，已保留本次恢复记录。\n");
    _exit(1);
}

// Both directories stay valid if this process is killed during the exchange.
// Paths are fixed; this helper cannot rename arbitrary files supplied by a caller.
int main(int argc, char** argv) {
    if (geteuid() != 0) return 2;
    if (argc == 2 && !strcmp(argv[1], "daemon-owner")) return daemonOwner();
    if (argc == 2 && !strcmp(argv[1], "workers-absent")) return workersAbsent();
    if (argc == 2 && !strcmp(argv[1], "start-service")) return startService();
    if (argc == 5 && !strcmp(argv[1], "watch-ksud")) return watchKsu(argv[2], argv[3], argv[4]);
    if (argc != 2 ||
        (strcmp(argv[1], "check") && strcmp(argv[1], "exchange"))) return 2;
    const char* next = "/data/adb/usblink/runtime/module-update/candidate";
    struct stat a{}, b{};
    if (lstat(live, &a) || lstat(next, &b) || !S_ISDIR(a.st_mode) ||
        !S_ISDIR(b.st_mode) || a.st_uid != 0 || b.st_uid != 0 || a.st_dev != b.st_dev) return 3;
    if (!strcmp(argv[1], "check")) return 0;
    if (syscall(SYS_renameat2, AT_FDCWD, live, AT_FDCWD, next, 2 /* RENAME_EXCHANGE */)) {
        fprintf(stderr, "Module directory exchange failed: %d\n", errno);
        return 4;
    }
    // Best effort metadata persistence; the transaction also inspects actual
    // build identities on resume instead of trusting its last phase alone.
    for (const char* parent : {"/data/adb/modules", "/data/adb/usblink/runtime/module-update"}) {
        int fd = open(parent, O_RDONLY | O_DIRECTORY | O_CLOEXEC);
        if (fd >= 0) { fsync(fd); close(fd); }
    }
    return 0;
}
