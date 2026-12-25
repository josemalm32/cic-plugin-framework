#include "runtime/sound.h"

/* Connections of the table of CicHighEceUsaSecond. */
static const unsigned conns[] = {0, 0x58 /* navigation voice -> speakers */, 0x2e /* microphone -> speech */};

#define ANSWER_MS 2000 /* for the car to list or remove a connection */
#define RETRY_MS  1000
#define TRIES     3    /* then not again until the request changes */
#define BUSY_MS   500  /* somebody else has the connection */
#define CHECK_MS  500  /* a held connection is still listed */
#define QUIET_MS  200  /* the module may ask for it again; its last sound ends */
#define TAKEN_MS  500  /* the module still wants it: time to see that it lost it and to stop writing */

enum { IDLE, ASKED, HELD, LEAVING, REMOVING };

static volatile uint32_t wants[CF_SOUND_SLOTS], has[CF_SOUND_SLOTS];
static volatile int front = -1;
static int phase, holder = -1, seen, tries, busy, last_slot = -1;
static uint32_t kind, last_want; /* of the holder; of the last target */
static unsigned stuck;           /* the car did not remove it: it is still ours */
static long since, retry_at, pause_ms;

uint32_t cf_sound_set(int slot, uint32_t want)
{
    if (slot < 0 || slot >= CF_SOUND_SLOTS || want > CICFW_SOUND_MIC) return CICFW_SOUND_NONE;
    if (wants[slot] != want) wants[slot] = want;
    return has[slot] == want ? want : CICFW_SOUND_NONE;
}

static int target(uint32_t *want)
{
    int i;
    if (front >= 0 && front < CF_SOUND_SLOTS && (*want = wants[front]) != 0) return front;
    *want = CICFW_SOUND_VOICE;
    if (holder >= 0 && wants[holder] == CICFW_SOUND_VOICE) return holder;
    for (i = 0; i < CF_SOUND_SLOTS; ++i)
        if (wants[i] == CICFW_SOUND_VOICE) return i;
    *want = CICFW_SOUND_NONE;
    return -1;
}

int cf_sound_due(long now, int screen)
{
    uint32_t want;
    int slot;
    front = screen;
    slot = target(&want);
    if (phase == IDLE)
        return slot != last_slot || want != last_want || (want && tries < TRIES && now - retry_at >= 0);
    if (slot != holder || want != kind)
        return phase != LEAVING || now - since >= pause_ms;
    return phase != HELD || now - since >= CHECK_MS;
}

static void idle(long now, long wait)
{
    phase = IDLE;
    holder = -1;
    retry_at = now + wait;
}

static void leave(long now)
{
    has[holder] = CICFW_SOUND_NONE;
    pause_ms = wants[holder] == kind ? TAKEN_MS : QUIET_MS;
    phase = LEAVING;
    since = now;
}

static void give_back(long now, const CfSoundOps *ops)
{
    ops->note("given back", conns[kind]);
    if (!ops->call(0, conns[kind])) ops->note("give back not sent", conns[kind]);
    phase = REMOVING;
    since = now;
}

void cf_sound_step(long now, const CfSoundOps *ops)
{
    uint32_t want;
    int slot = target(&want), mine, listed;
    if (slot != last_slot || want != last_want) {
        last_slot = slot;
        last_want = want;
        tries = busy = 0;
        if (phase == IDLE) retry_at = now;
    }
    mine = slot == holder && want == kind;
    switch (phase) {
    case IDLE:
        if (!want || tries >= TRIES || now - retry_at < 0) break;
        if (conns[want] != stuck && ops->listed(conns[want]) == 1) {
            if (!busy) ops->note("in use by the car, waiting", conns[want]);
            busy = 1;
            retry_at = now + BUSY_MS;
            break;
        }
        busy = seen = 0;
        ops->note("asked for", conns[want]);
        if (!ops->call(1, conns[want])) {
            ops->note("request not sent", conns[want]);
            ++tries;
            retry_at = now + RETRY_MS;
            break;
        }
        holder = slot;
        kind = want;
        phase = ASKED;
        since = now;
        break;
    case ASKED:
        if (!mine) { leave(now); break; }
        listed = ops->listed(conns[kind]);
        if (listed == 1) { /* reported one step later: the route needs a moment */
            if (!seen) { seen = 1; break; }
            ops->note("granted", conns[kind]);
            tries = 0;
            stuck = 0;
            phase = HELD;
            since = now;
            has[holder] = kind;
        } else if (now - since > ANSWER_MS) {
            ops->note(listed ? "no connection table" : "refused", conns[kind]);
            ++tries;
            give_back(now, ops); /* it may still come */
        }
        break;
    case HELD:
        if (!mine) { leave(now); break; }
        since = now;
        if (ops->listed(conns[kind]) == 0) {
            ops->note("taken by the car", conns[kind]);
            has[holder] = CICFW_SOUND_NONE;
            idle(now, RETRY_MS);
        }
        break;
    case LEAVING:
        if (mine) { /* wanted again in time */
            phase = ASKED;
            since = now;
            break;
        }
        if (now - since >= pause_ms) give_back(now, ops);
        break;
    default:
        if (ops->listed(conns[kind]) != 1) idle(now, tries ? RETRY_MS : 0);
        else if (now - since > ANSWER_MS) {
            ops->note("still listed", conns[kind]);
            stuck = conns[kind];
            idle(now, RETRY_MS);
        }
        break;
    }
}

void cf_sound_stop(const CfSoundOps *ops)
{
    int i;
    for (i = 0; i < CF_SOUND_SLOTS; ++i) wants[i] = has[i] = CICFW_SOUND_NONE;
    if (phase == ASKED || phase == HELD || phase == LEAVING) ops->call(0, conns[kind]);
    idle(0, 0);
    front = last_slot = -1;
    last_want = CICFW_SOUND_NONE;
    tries = busy = 0;
}
