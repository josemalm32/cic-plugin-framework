#include "autoguard.h"
#include <fcntl.h>
#include <pthread.h>
#include <unistd.h>
#ifdef _WIN32
#define fsync(f) ((void)(f))
#endif

static const char *g_path;
static unsigned g_ms;
static void (*g_stable)(void);

static unsigned read_count(const char *path)
{
    char b[8];
    unsigned v = 0;
    int f = open(path, O_RDONLY), n, i;
    if (f < 0)
        return 0;
    n = (int)read(f, b, sizeof b);
    close(f);
    for (i = 0; i < n && b[i] >= '0' && b[i] <= '9'; ++i)
        v = v * 10 + (unsigned)(b[i] - '0');
    return v;
}

static void write_count(const char *path, unsigned v)
{
    char b[2];
    int f = open(path, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (f < 0)
        return;
    b[0] = (char)('0' + (v > 9 ? 9 : v));
    b[1] = 10; /* '\n' */
    if (write(f, b, 2) == 2)
        fsync(f); /* a watchdog restart must not lose the count */
    close(f);
}

static void *wait_stable(void *arg)
{
    unsigned left;
    (void)arg;
    for (left = g_ms; left >= 1000u; left -= 1000u)
        sleep(1);
    if (left)
        usleep(left * 1000u);
    unlink(g_path);
    if (g_stable)
        g_stable();
    return 0;
}

int cf_autoguard_blocked(const char *path, unsigned max)
{
    return read_count(path) >= max;
}

void cf_autoguard_begin(const char *path, unsigned stable_ms, void (*stable)(void))
{
    pthread_t thread;
    g_path = path;
    g_ms = stable_ms;
    g_stable = stable;
    write_count(path, read_count(path) + 1);
    if (pthread_create(&thread, 0, wait_stable, 0) != 0)
        unlink(path);
    else
        pthread_detach(thread);
}
