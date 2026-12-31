/* Place and size limit of the log files, shared by the runtime, cicfw-app and cfwdiagd. */
#ifndef CF_LOGFILE_H
#define CF_LOGFILE_H
#include <stdio.h>
#include <sys/stat.h>

#ifndef CF_LOG_ROOT
#define CF_LOG_ROOT "/mnt/hbdebug/cicfw/logs"
#endif
#ifndef CF_LOG_FLAG
#define CF_LOG_FLAG "/mnt/hbdebug/cicfw/logs.on" /* there while Settings > CFW > Logging is on */
#endif
#ifndef CF_LOG_MAX
#define CF_LOG_MAX (1024L * 1024L)
#endif

/* A full file becomes <file>.1, replacing the earlier one. */
static __attribute__((unused)) void cf_log_trim(const char *file)
{
    char old[256];
    struct stat st;
    int n;
    if (stat(file, &st) || (long)st.st_size < CF_LOG_MAX) return;
    n = snprintf(old, sizeof old, "%s.1", file);
    if (n > 0 && (unsigned)n < sizeof old) rename(file, old);
}
#endif
