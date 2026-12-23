/* cf_log_quota: oldest first, open files keep working, nothing touched under the limit. */
#include "runtime/logquota.h"
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <utime.h>
#ifdef _WIN32
#include <direct.h>
#define make_dir(p) _mkdir(p)
#else
#define make_dir(p) mkdir(p, 0755)
#endif
#define ROOT "out/host/logquota"
static int failed;
static void check(int ok, const char *what) { if (!ok) { ++failed; printf("FAIL %s\n", what); } }
static void fill(const char *path, int kb, long when)
{
    static char block[1024];
    struct utimbuf t;
    FILE *f = fopen(path, "wb");
    if (!f) { check(0, path); return; }
    while (kb--) fwrite(block, 1, sizeof block, f);
    fclose(f);
    t.actime = t.modtime = when;
    utime(path, &t);
}
static long size(const char *path) { struct stat st; return stat(path, &st) ? -1L : (long)st.st_size; }

int main(void)
{
    FILE *open_file;
    make_dir(ROOT); make_dir(ROOT "/a"); make_dir(ROOT "/b");
    fill(ROOT "/framework.log", 10, 1000004000L);
    fill(ROOT "/a/plugin.log", 20, 1000003000L);
    fill(ROOT "/a/plugin.log.1", 30, 1000001000L);
    fill(ROOT "/b/plugin.log", 40, 1000002000L);
    check(cf_log_quota(ROOT, 100) == 100, "at the limit");
    check(size(ROOT "/a/plugin.log.1") == 30720, "nothing emptied at the limit");
    check(cf_log_quota(ROOT, 75) == 70, "just over");
    check(size(ROOT "/a/plugin.log.1") == 0 && size(ROOT "/b/plugin.log") == 40960, "oldest first");
    open_file = fopen(ROOT "/b/plugin.log", "ab");
    check(cf_log_quota(ROOT, 30) == 30, "next oldest");
    check(open_file && fputs("more", open_file) >= 0 && fclose(open_file) == 0 && size(ROOT "/b/plugin.log") == 4,
          "a file held open goes on from the start");
    check(cf_log_quota(ROOT, 0) == 0, "no room at all");
    fill(ROOT "/framework.log", 10, 1000L);
    fill(ROOT "/a/plugin.log.1", 30, 1000001000L);
    check(cf_log_quota(ROOT, 20) == 10 && size(ROOT "/framework.log") == 10240, "a .1 before a log dated 1970");
    check(cf_log_quota(ROOT "/missing", 1) == 0, "no folder");
    if (!failed) printf("test_logquota OK\n");
    return failed != 0;
}
