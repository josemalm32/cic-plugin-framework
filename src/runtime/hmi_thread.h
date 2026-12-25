#ifndef CF_RUNTIME_HMI_THREAD_H
#define CF_RUNTIME_HMI_THREAD_H
/* Runs a function on the HMI thread of HmiMain, through its own queue. HmiMain's services belong to one
 * thread: used from another one they end HmiMain. */

typedef void (*CfHmiFn)(void *object, int id, void *run);
typedef struct CfHmiJob { unsigned long runnable[16], vtable[12]; } CfHmiJob;

/* pu: CHmiProcUnit of the HMI thread, captured by the bootstrap. Row of the build (CF_BUILD_*), -1 = unknown. */
enum { CF_BUILD_9283417A, CF_BUILD_1121A, CF_BUILD_1123S, CF_BUILDS };
int cf_hmi_thread_arm(void *pu);
int cf_hmi_thread_here(void); /* 1 = the caller is on it */
/* One job at a time per CfHmiJob: not again until fn has run. 0 = queued. */
int cf_hmi_thread_post(CfHmiJob *job, CfHmiFn fn);
#endif
