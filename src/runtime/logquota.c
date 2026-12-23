#include "runtime/logquota.h"

#include <dirent.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>

struct Scan {
    unsigned long total;
    time_t when;
    int previous; /* oldest is a <file>.1 */
    char oldest[512];
};

static void look(struct Scan *s, const char *directory, int depth)
{
    char path[512];
    struct dirent *e;
    struct stat st;
    DIR *d = opendir(directory);
    if (!d) return;
    while ((e = readdir(d)) != NULL) {
        if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..")) continue;
        if (strlen(directory) + strlen(e->d_name) + 2 > sizeof path) continue;
        sprintf(path, "%s/%s", directory, e->d_name);
        if (stat(path, &st)) continue;
        if (S_ISDIR(st.st_mode)) {
            if (depth) look(s, path, depth - 1);
        } else if (S_ISREG(st.st_mode) && st.st_size > 0) {
            /* A .1 goes first whatever its date: the clock of the CIC may start in 1970. */
            size_t n = strlen(path);
            int previous = n > 2 && !strcmp(path + n - 2, ".1");
            s->total += (unsigned long)((st.st_size + 1023) / 1024);
            if (!s->oldest[0] || previous > s->previous ||
                (previous == s->previous && st.st_mtime < s->when)) {
                s->previous = previous;
                s->when = st.st_mtime;
                strcpy(s->oldest, path);
            }
        }
    }
    closedir(d);
}

unsigned long cf_log_quota(const char *root, unsigned long limit_kb)
{
    struct Scan s;
    unsigned long before = 0;
    for (;;) {
        FILE *f;
        memset(&s, 0, sizeof s);
        look(&s, root, 1);
        if (s.total <= limit_kb || !s.oldest[0]) break;
        if (before && s.total >= before) break; /* written faster than emptied: next time */
        before = s.total;
        f = fopen(s.oldest, "wb");
        if (!f) break;
        fclose(f);
    }
    return s.total;
}
