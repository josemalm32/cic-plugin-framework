#include "runtime/sound.h"
#include <stdio.h>
#include <string.h>

static int fails;
#define CHECK(c) do { if (!(c)) { printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #c); ++fails; } } while (0)

/* A car that lists a connection LAG ms after it is asked for, and removes it as late. */
#define LAG 300
static long now;
static unsigned table, car, coming, going, calls, bad;
static long at;
static int refuse, blind, keeps, unsent;

static void car_run(void)
{
    if (coming && now - at >= LAG) { table = coming; coming = 0; }
    if (going && now - at >= LAG && !keeps) { if (table == going) table = 0; going = 0; }
}
static int listed(unsigned c) { car_run(); return blind ? -1 : c == table || c == car; }
static int call(int build, unsigned c)
{
    ++calls; car_run();
    if (unsent) return 0;
    if (build) { if (table || coming || car == c) ++bad; if (!refuse) { coming = c; at = now; } }
    else { if (coming == c) coming = 0; if (table == c) { going = c; at = now; } }
    return 1;
}
static void note(const char *t, unsigned c) { (void)t; (void)c; }
static const CfSoundOps ops = {listed, call, note};

static void run(long ms, int front)
{
    long end = now + ms;
    for (; now < end; now += 100)
        if (cf_sound_due(now, front)) cf_sound_step(now, &ops);
}
static uint32_t has(int slot, uint32_t want) { return cf_sound_set(slot, want); }

int main(void)
{
    unsigned n;
    CHECK(!has(-1, 1) && !has(8, 1) && !has(0, 3));
    run(1000, -1); CHECK(!calls);
    /* Voice in background. */
    CHECK(!has(2, CICFW_SOUND_VOICE)); run(200, -1); CHECK(calls == 1 && !has(2, CICFW_SOUND_VOICE));
    run(600, -1); CHECK(table == 0x58 && has(2, CICFW_SOUND_VOICE) == CICFW_SOUND_VOICE);
    run(5000, -1); CHECK(calls == 1);
    /* Not given back when it is wanted again at once. */
    CHECK(!has(2, 0)); run(100, -1); has(2, CICFW_SOUND_VOICE); run(500, -1);
    CHECK(calls == 1 && has(2, CICFW_SOUND_VOICE));
    has(2, 0); run(1000, -1); CHECK(calls == 2 && !table);
    /* The microphone needs the screen, and the module on screen goes first. */
    has(3, CICFW_SOUND_MIC); run(3000, -1); CHECK(calls == 2 && !has(3, CICFW_SOUND_MIC));
    has(2, CICFW_SOUND_VOICE); run(1000, -1); CHECK(has(2, CICFW_SOUND_VOICE));
    run(200, 3); CHECK(!has(2, CICFW_SOUND_VOICE) && table == 0x58); /* told before it goes */
    run(1800, 3); CHECK(table == 0x2e && has(3, CICFW_SOUND_MIC) == CICFW_SOUND_MIC && !has(2, CICFW_SOUND_VOICE));
    run(2500, -1); CHECK(table == 0x58 && has(2, CICFW_SOUND_VOICE) && !has(3, CICFW_SOUND_MIC));
    has(3, 0);
    /* Only one module speaks. */
    has(1, CICFW_SOUND_VOICE); run(2000, -1); CHECK(has(2, CICFW_SOUND_VOICE) && !has(1, CICFW_SOUND_VOICE));
    has(2, 0); run(2500, -1); CHECK(!has(2, 0) && has(1, CICFW_SOUND_VOICE));
    /* The car takes it and uses it for itself. */
    table = 0; run(700, -1); CHECK(!has(1, CICFW_SOUND_VOICE)); car = 0x58;
    n = calls; run(4000, -1); CHECK(calls == n);
    car = 0; run(2000, -1); CHECK(has(1, CICFW_SOUND_VOICE));
    has(1, 0); run(1500, -1); CHECK(!table);
    /* Refused: three times, then not until the request changes. */
    refuse = 1; n = calls; has(1, CICFW_SOUND_VOICE); run(30000, -1);
    CHECK(calls == n + 6 && !has(1, CICFW_SOUND_VOICE));
    refuse = 0; has(1, 0); run(200, -1); has(1, CICFW_SOUND_VOICE); run(1000, -1); CHECK(has(1, CICFW_SOUND_VOICE));
    /* The car does not remove it: still ours, so the next request does not wait for it. */
    keeps = 1; has(1, 0); run(5000, -1); has(1, CICFW_SOUND_VOICE); n = bad; run(3000, -1);
    CHECK(has(1, CICFW_SOUND_VOICE)); bad = n; keeps = 0; going = 0; coming = 0;
    has(1, 0); run(2000, -1); CHECK(!table);
    /* Without a table nothing is granted. */
    blind = 1; has(1, CICFW_SOUND_VOICE); run(20000, -1); CHECK(!has(1, CICFW_SOUND_VOICE));
    blind = 0; has(1, 0); run(1000, -1); table = coming = 0;
    unsent = 1; n = calls; has(1, CICFW_SOUND_VOICE); run(20000, -1); CHECK(calls == n + 3); unsent = 0;
    has(1, 0); run(200, -1);
    /* The runtime ends. */
    has(0, CICFW_SOUND_VOICE); run(1500, -1); CHECK(has(0, CICFW_SOUND_VOICE));
    cf_sound_stop(&ops); CHECK(going == 0x58); run(3000, -1); car_run(); CHECK(!table && !coming && !bad);
    if (!fails) puts("test_sound OK");
    return fails != 0;
}
