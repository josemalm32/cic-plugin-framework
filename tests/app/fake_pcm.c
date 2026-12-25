/* Sound devices for the Linux test: the samples go to CFW_FAKE_PCM_LOG, at their real speed. */
#include "app/pcm.h"
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>
static unsigned long total;
static int mic = -1;
static void put(const char *what, unsigned long n)
{ FILE *f = fopen(getenv("CFW_FAKE_PCM_LOG"), "a"); if (f) { fprintf(f, "%s %lu\n", what, n); fclose(f); } }
int cf_pcm_open(int m) { if (mic >= 0) put("BAD", 0); mic = m; total = 0; put(m ? "mic" : "voice", 0); return 0; }
static int run(unsigned n, int (*go)(void))
{
    if (mic < 0) put("BAD", 1);
    for (; n; ) { unsigned k = n < 160 ? n : 160; if (!go()) return -1; usleep(10000); n -= k; total += k; }
    return go() ? 0 : -1;
}
int cf_pcm_play(const int16_t *s, unsigned n, int (*go)(void)) { (void)s; return run(n, go); }
int cf_pcm_finish(int (*go)(void)) { return go() ? 0 : -1; }
int cf_pcm_record(int16_t *s, unsigned n, int (*go)(void)) { unsigned i; for (i = 0; i < n; ++i) s[i] = 1000; return run(n, go); }
void cf_pcm_close(void) { put("close", total); mic = -1; }
