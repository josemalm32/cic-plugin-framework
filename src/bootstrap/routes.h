/* Routes-mode context (CFW 0.8.6+). Each loader owns one persistent context.
 * magic lets the runtime reject the context of a pre-0.8.6 bootstrap (which
 * passes its CicFwLoader, first field = loader state 0..3). */
#define CF_ROUTE_MAGIC 0x43465254u /* "CFRT" */
typedef struct CfRoute {
    unsigned magic;
    void *app;
    const char *target; /* @settings = package management, else plugin ID or slot */
    unsigned caps;
    void *hmi; /* CFW 0.9.7+, only with CF_CAP_HMI_THREAD: CHmiProcUnit of the HMI thread */
} CfRoute;
/* Bootstrap to runtime only; never passed on to modules. */
#define CF_CAP_HMI_THREAD 0x80000000u
