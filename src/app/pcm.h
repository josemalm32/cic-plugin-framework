#ifndef CF_APP_PCM_H
#define CF_APP_PCM_H
/* Sound devices of io-audio for cicfw-app: 16 kHz, 16 bits, mono. One open device; the caller locks.
 * go: asked at least every 100 ms, 0 = stop at once. All return 0, or -1 failed or stopped. */
#include <stdint.h>

int cf_pcm_open(int microphone);
int cf_pcm_play(const int16_t *samples, unsigned count, int (*go)(void));
int cf_pcm_finish(int (*go)(void)); /* plays what is waiting */
int cf_pcm_record(int16_t *samples, unsigned count, int (*go)(void));
void cf_pcm_close(void);
#endif
