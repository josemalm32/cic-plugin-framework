#ifndef CF_LOGQUOTA_H
#define CF_LOGQUOTA_H
/* Empties files in root and in its folders, first every <file>.1 and then the oldest, until all of them fit in limit_kb.
 * Emptied, not deleted: a process that still has the file open would keep the space.
 * Returns the KB in use afterwards. */
unsigned long cf_log_quota(const char *root, unsigned long limit_kb);
#endif
