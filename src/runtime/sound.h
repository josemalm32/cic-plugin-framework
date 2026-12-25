#ifndef CF_RUNTIME_SOUND_H
#define CF_RUNTIME_SOUND_H
/*
 * Sound connections for modules and apps. The car routes the navigation voice and the microphone only while its
 * connection master holds a connection, and only HmiMain can ask for one. A module says what it needs; CFW
 * asks on the HMI thread, reports what the car granted and gives it back. The module opens the sound device.
 * sound.c decides (host tested); sound_hmi.c calls HmiMain, only on known builds.
 *
 * There is one connection at a time. The module on screen goes first; in background only the voice is served.
 */
#include "cicfw/module.h"

#define CF_SOUND_SLOTS 8

typedef struct CfSoundOps {
    int (*listed)(unsigned conn);          /* 1 in the connection table of the car, 0 not, -1 unknown */
    int (*call)(int build, unsigned conn); /* ask for it (1) or give it back (0); 0 = not sent */
    void (*note)(const char *text, unsigned conn);
} CfSoundOps;

/* Any thread. Says what the module needs from now on; returns what it has. */
uint32_t cf_sound_set(int slot, uint32_t want);
/* front: slot of the module on screen, or -1. 1 = cf_sound_step has something to do. */
int cf_sound_due(long now, int front);
/* HMI thread, never at the same time as cf_sound_due. */
void cf_sound_step(long now, const CfSoundOps *ops);
/* HMI thread. Gives back what is held and forgets every request. */
void cf_sound_stop(const CfSoundOps *ops);

/* sound_hmi.c. build: from cf_hmi_thread_arm(). 0 = usable. */
int cf_sound_arm(int build);
void cf_sound_poll(long now, int front);
void cf_sound_shutdown(void);
#endif
