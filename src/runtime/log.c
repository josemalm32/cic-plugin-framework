#ifndef _QNX_SOURCE
#define _QNX_SOURCE
#endif
#include "runtime/log.h"
#include "runtime/logfile.h"
#include "runtime/logquota.h"
#include "runtime/catalog.h"

#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <sched.h>
#include <signal.h>
#include <spawn.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <time.h>
#include <unistd.h>


#define LOG_QUEUE_SIZE 64
#define LOG_DISK_SHARE 20.0 /* all the logs together: 1/20 = 5% of the disk */
#define LOG_CHECK_S 60

static struct LogRecord {
    char id[CF_ID_MAX];
    char text[512];
} queue[LOG_QUEUE_SIZE];
static unsigned head, count, dropped;
#ifndef CF_LOG_FLAG
#define CF_LOG_FLAG "/mnt/hbdebug/cicfw/logs.on"
#endif
static int started, enabled;
static pthread_mutex_t queue_lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t available = PTHREAD_COND_INITIALIZER;
static clockid_t available_clk = CLOCK_REALTIME;

int cf_log_paths(const char *id, char *directory, unsigned directory_size,
                 char *file, unsigned file_size)
{
    int n;
    if (id && !cf_id_valid(id))
        return -1;
    n = id ? snprintf(directory, directory_size, "%s/%s", CF_LOG_ROOT, id)
           : snprintf(directory, directory_size, "%s", CF_LOG_ROOT);
    if (n < 0 || (unsigned)n >= directory_size)
        return -1;
    n = snprintf(file, file_size, "%s/%s", directory, id ? "plugin.log" : "framework.log");
    return n >= 0 && (unsigned)n < file_size ? 0 : -1;
}

static int log_open(const char *id)
{
    char directory[CF_PATH_MAX], file[CF_PATH_MAX];
    if (cf_log_paths(id, directory, sizeof directory, file, sizeof file) != 0) {
        errno = EINVAL;
        return -1;
    }
    if (mkdir(CF_LOG_ROOT, 0755) != 0 && errno != EEXIST)
        return -1;
    if (id && mkdir(directory, 0755) != 0 && errno != EEXIST)
        return -1;
    cf_log_trim(file);
    return open(file, O_WRONLY | O_APPEND | O_CREAT | O_CLOEXEC, 0644);
}

static void append(const char *id, const char *text)
{
    int fd = log_open(id);
    if (fd >= 0) {
        ssize_t result;
        do {
            result = write(fd, text, strlen(text));
        } while (result < 0 && errno == EINTR);
        close(fd);
    }
}

static void quota(void)
{
    struct statvfs disk;
    if (statvfs(CF_LOG_ROOT, &disk) == 0 && disk.f_blocks)
        cf_log_quota(CF_LOG_ROOT, (unsigned long)((double)disk.f_blocks * disk.f_frsize / 1024.0 / LOG_DISK_SHARE));
}

/* The runtime and its logger stay mapped for the lifetime of HmiMain. */
static void *writer(void *unused)
{
    struct timespec now, until;
    time_t checked = 0;
    (void)unused;
    for (;;) {
        struct LogRecord record;
        unsigned lost;
        clock_gettime(CLOCK_MONOTONIC, &now);
        if (!checked || now.tv_sec - checked >= LOG_CHECK_S) {
            quota();
            checked = now.tv_sec ? now.tv_sec : 1;
        }
        pthread_mutex_lock(&queue_lock);
        if (count == 0) { /* apps write to their files by themselves: look now and then */
            clock_gettime(available_clk, &until);
            until.tv_sec += LOG_CHECK_S;
            pthread_cond_timedwait(&available, &queue_lock, &until);
        }
        if (count == 0) {
            pthread_mutex_unlock(&queue_lock);
            continue;
        }
        record = queue[head];
        head = (head + 1) % LOG_QUEUE_SIZE;
        --count;
        lost = dropped;
        dropped = 0;
        pthread_mutex_unlock(&queue_lock);
        append(record.id[0] ? record.id : NULL, record.text);
        if (lost) {
            char text[96];
            snprintf(text, sizeof text, "%ld logger: %u records dropped (queue full)\n",
                     (long)time(NULL), lost);
            append(NULL, text);
        }
    }
    return NULL;
}

int cf_log_start(void)
{
    pthread_t thread;
    pthread_attr_t attributes;
    int initial = access(CF_LOG_FLAG, F_OK) == 0;
    pthread_mutex_lock(&queue_lock);
    if (!started && pthread_attr_init(&attributes) == 0) {
#if !defined(_WIN32) && !defined(__APPLE__)
        pthread_condattr_t cattr;
        if (pthread_condattr_init(&cattr) == 0) {
            if (pthread_condattr_setclock(&cattr, CLOCK_MONOTONIC) == 0) {
                pthread_cond_destroy(&available);
                if (pthread_cond_init(&available, &cattr) == 0) available_clk = CLOCK_MONOTONIC;
                else pthread_cond_init(&available, 0);
            }
            pthread_condattr_destroy(&cattr);
        }
#endif
        if (pthread_attr_setdetachstate(&attributes, PTHREAD_CREATE_DETACHED) == 0)
            started = pthread_create(&thread, &attributes, writer, NULL) == 0;
        pthread_attr_destroy(&attributes);
    }
    enabled = initial;
    pthread_mutex_unlock(&queue_lock);
    return initial;
}

int cf_log_enabled(void)
{
    int on;
    pthread_mutex_lock(&queue_lock);
    on = enabled;
    pthread_mutex_unlock(&queue_lock);
    return on;
}

int cf_log_set(int on)
{
    if (on) {
        int fd = open(CF_LOG_FLAG, O_WRONLY | O_CREAT | O_CLOEXEC, 0644);
        if (fd < 0 || close(fd) != 0) return -1;
    } else if (unlink(CF_LOG_FLAG) && errno != ENOENT) {
        return -1;
    }
    pthread_mutex_lock(&queue_lock);
    enabled = on;
    if (!on) head = count = dropped = 0;
    pthread_mutex_unlock(&queue_lock);
    return 0;
}

void cf_log(const char *id, const char *event, const char *detail)
{
    struct LogRecord *record;
    if (id && !cf_id_valid(id))
        return;
    pthread_mutex_lock(&queue_lock);
    if (!enabled) {
        pthread_mutex_unlock(&queue_lock);
        return;
    }
    if (started && count < LOG_QUEUE_SIZE) {
        record = &queue[(head + count) % LOG_QUEUE_SIZE];
        strcpy(record->id, id ? id : "");
        snprintf(record->text, sizeof record->text, "%ld %.200s%s%.270s\n",
                 (long)time(NULL), event, detail ? " " : "", detail ? detail : "");
        ++count;
        pthread_cond_signal(&available);
    } else if (started) {
        ++dropped;
    }
    pthread_mutex_unlock(&queue_lock);
}

static int spawn_with_log(const char *id, const char *path, char *const argv[], int in, int out,
                          int count, const struct inheritance *how)
{
    pid_t pid;
    int saved, fd_map[4], fd;
    fd = cf_log_enabled() ? log_open(id) : -1;
    if (fd < 0) /* off, or a full or damaged disk: the app starts without a log */
        fd = open("/dev/null", O_WRONLY | O_CLOEXEC);
    if (fd < 0)
        return -1;
    fd_map[STDIN_FILENO] = in;
    fd_map[STDOUT_FILENO] = fd;
    fd_map[STDERR_FILENO] = fd;
    fd_map[3] = out;
    pid = spawn(path, count, fd_map, how, argv, NULL);
    saved = errno;
    close(fd);
    if (pid < 0)
        errno = saved;
    return (int)pid;
}

int cf_log_spawn(const char *id, const char *path, char *const argv[])
{
    return spawn_with_log(id, path, argv, SPAWN_FDCLOSED, SPAWN_FDCLOSED, 3, NULL);
}

int cf_log_spawn_app(const char *id, const char *path, char *const argv[], int in, int out)
{
    struct inheritance how;
    memset(&how, 0, sizeof how);
    how.flags = SPAWN_EXPLICIT_SCHED | SPAWN_SETSIGMASK;
    how.policy = SCHED_RR;
    how.param.sched_priority = 10; /* HmiMain runs at 11 */
    sigemptyset(&how.sigmask);
    return spawn_with_log(id, path, argv, in, out, 4, &how);
}
