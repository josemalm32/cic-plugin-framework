#ifndef CF_AUTOGUARD_H
#define CF_AUTOGUARD_H
/* Counts, in a file, the boots in a row with autostarted native modules that did not last
 * stable_ms. A module inside HmiMain can take the HMI down; this ends such a restart loop. */
int cf_autoguard_blocked(const char *path, unsigned max);
/* Count this boot. The count is cleared after stable_ms, on a thread of its own that then
 * calls stable(). Without the thread the count is cleared at once: never block blindly. */
void cf_autoguard_begin(const char *path, unsigned stable_ms, void (*stable)(void));
#endif
