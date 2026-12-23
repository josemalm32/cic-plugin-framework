#ifndef CF_RUNTIME_LOG_H
#define CF_RUNTIME_LOG_H

/* A NULL id addresses the framework's own log. */
int cf_log_start(void);
int cf_log_set(int enabled);
int cf_log_enabled(void);
void cf_log(const char *id, const char *event, const char *detail);
int cf_log_spawn(const char *id, const char *path, char *const argv[]);
/* Same with a pipe on 0 and another on 3, below the priority of HmiMain. */
int cf_log_spawn_app(const char *id, const char *path, char *const argv[], int in, int out);
int cf_log_paths(const char *id, char *directory, unsigned directory_size,
                 char *file, unsigned file_size);

#endif
