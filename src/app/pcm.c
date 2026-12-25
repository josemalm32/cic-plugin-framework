/* FABNavi (playback) and FACBMIC (capture) through the library of the CIC, loaded on first use: no app that
 * makes no sound depends on it. Never blocks in the device: its connection can be taken away at any time. */
#include "app/pcm.h"
#include <dlfcn.h>
#include <errno.h>
#include <string.h>
#include <sys/asoundlib.h>
#include <sys/select.h>
#include <unistd.h>

#define FUNCTIONS(F) F(open) F(close) F(nonblock_mode) F(file_descriptor) F(plugin_set_disable) F(plugin_params) \
    F(plugin_prepare) F(plugin_setup) F(plugin_status) F(plugin_flush) F(plugin_write) F(plugin_read)
#define MEMBER(name) __typeof__(&snd_pcm_##name) name;
static struct { FUNCTIONS(MEMBER) } snd;

#define FRAG_MAX 4096
#define MIC_VOICES 4
#define MIC_VOICE  1 /* the microphone; the other voices of the device are silent */
#define STALL_MS 1000 /* a device that takes or gives nothing for this long has failed */

static snd_pcm_t *pcm;
static int channel, fd, frag;
static unsigned fill, at;      /* samples waiting in block (playback), or left in it (capture) */
static int16_t block[FRAG_MAX / 2];

static int load(void)
{
    static int state;
    void *lib;
    if (state) return state;
    state = -1;
    lib = dlopen("libasound.so.2", RTLD_NOW);
    if (!lib) return state;
#define FIND(name) if (!(snd.name = (__typeof__(snd.name))dlsym(lib, "snd_pcm_" #name))) return state;
    FUNCTIONS(FIND)
    return state = 1;
}

static int status(void)
{
    snd_pcm_channel_status_t st;
    memset(&st, 0, sizeof st);
    st.channel = channel;
    return snd.plugin_status(pcm, &st) < 0 ? -1 : st.status;
}

static void ready(int ms)
{
    fd_set set;
    struct timeval t;
    if (fd < 0) { usleep((unsigned)ms * 1000u); return; }
    FD_ZERO(&set);
    FD_SET(fd, &set);
    t.tv_sec = 0;
    t.tv_usec = ms * 1000L;
    select(fd + 1, channel == SND_PCM_CHANNEL_CAPTURE ? &set : 0, channel == SND_PCM_CHANNEL_CAPTURE ? 0 : &set, 0, &t);
}

int cf_pcm_open(int microphone)
{
    snd_pcm_channel_params_t p;
    snd_pcm_channel_setup_t setup;
    int bytes = microphone ? 2 * MIC_VOICES : 2;
    if (pcm || load() < 0) return -1;
    channel = microphone ? SND_PCM_CHANNEL_CAPTURE : SND_PCM_CHANNEL_PLAYBACK;
    if (snd.open(&pcm, 0, 0, microphone ? SND_PCM_OPEN_CAPTURE : SND_PCM_OPEN_PLAYBACK) < 0) { pcm = 0; return -1; }
    snd.plugin_set_disable(pcm, PLUGIN_DISABLE_MMAP);
    memset(&p, 0, sizeof p);
    p.channel = channel;
    p.mode = SND_PCM_MODE_BLOCK;
    p.format.interleave = 1;
    p.format.format = SND_PCM_SFMT_S16_LE;
    p.format.rate = 16000;
    p.format.voices = microphone ? MIC_VOICES : 1;
    p.start_mode = SND_PCM_START_DATA;
    p.stop_mode = SND_PCM_STOP_STOP;
    p.buf.block.frag_size = microphone ? 2048 : 1024;
    p.buf.block.frags_min = 1;
    p.buf.block.frags_max = microphone ? -1 : 12;
    memset(&setup, 0, sizeof setup);
    setup.channel = channel;
    if (snd.plugin_params(pcm, &p) < 0 || snd.plugin_prepare(pcm, channel) < 0 || snd.plugin_setup(pcm, &setup) < 0) {
        cf_pcm_close();
        return -1;
    }
    frag = setup.buf.block.frag_size;
    if (frag <= 0 || frag > FRAG_MAX) frag = p.buf.block.frag_size;
    frag -= frag % bytes;
    snd.nonblock_mode(pcm, 1);
    fd = snd.file_descriptor(pcm, channel);
    fill = at = 0;
    return 0;
}

static int put_block(int (*go)(void))
{
    const char *p = (const char *)block;
    int left = frag, waited = 0, restarts = 0;
    while (left > 0) {
        int n, st;
        if (!go()) return -1;
        errno = 0;
        n = snd.plugin_write(pcm, p, (size_t)left);
        if (n > 0) { p += n; left -= n; waited = 0; continue; }
        st = status();
        if (st == SND_PCM_STATUS_UNDERRUN || st == SND_PCM_STATUS_READY) { /* ran dry: start again */
            if (++restarts > 3 || snd.plugin_prepare(pcm, channel) < 0) return -1;
            continue;
        }
        if ((n < 0 && errno != EAGAIN && n != -EAGAIN) || waited >= STALL_MS) return -1;
        ready(100);
        waited += 100;
    }
    return 0;
}

int cf_pcm_play(const int16_t *samples, unsigned count, int (*go)(void))
{
    if (!pcm || channel != SND_PCM_CHANNEL_PLAYBACK) return -1;
    while (count) {
        unsigned n = (unsigned)frag / 2u - fill;
        if (n > count) n = count;
        memcpy(block + fill, samples, n * 2u);
        fill += n;
        samples += n;
        count -= n;
        if (fill < (unsigned)frag / 2u) break;
        fill = 0;
        if (put_block(go)) return -1;
    }
    return go() ? 0 : -1;
}

int cf_pcm_finish(int (*go)(void))
{
    int waited;
    if (!pcm || channel != SND_PCM_CHANNEL_PLAYBACK) return -1;
    if (fill) {
        memset(block + fill, 0, (size_t)frag - fill * 2u);
        fill = 0;
        if (put_block(go)) return -1;
    }
    for (waited = 0; waited < STALL_MS; waited += 20) {
        snd_pcm_channel_status_t st;
        if (!go()) return -1;
        memset(&st, 0, sizeof st);
        st.channel = channel;
        if (snd.plugin_status(pcm, &st) < 0 || st.status != SND_PCM_STATUS_RUNNING || st.count <= 0) break;
        usleep(20000);
    }
    return 0;
}

int cf_pcm_record(int16_t *samples, unsigned count, int (*go)(void))
{
    int waited = 0;
    if (!pcm || channel != SND_PCM_CHANNEL_CAPTURE) return -1;
    while (count) {
        int n, st;
        if (!go()) return -1;
        if (at < fill) {
            *samples++ = block[at * MIC_VOICES + MIC_VOICE];
            ++at;
            --count;
            continue;
        }
        ready(100);
        errno = 0;
        n = snd.plugin_read(pcm, block, (size_t)frag); /* also after a timeout: the first read starts the capture */
        at = 0;
        fill = n > 0 ? (unsigned)n / (2u * MIC_VOICES) : 0;
        if (n > 0) { waited = 0; continue; }
        st = status();
        if ((st == SND_PCM_STATUS_OVERRUN || st == SND_PCM_STATUS_READY) && snd.plugin_prepare(pcm, channel) < 0) return -1;
        if (n < 0 && errno != EAGAIN && n != -EAGAIN && st == SND_PCM_STATUS_RUNNING) return -1;
        if ((waited += 100) > STALL_MS) return -1;
        usleep(5000);
    }
    return 0;
}

void cf_pcm_close(void)
{
    if (!pcm) return;
    snd.plugin_flush(pcm, channel);
    snd.close(pcm);
    pcm = 0;
}
