/* Drives the real supervisor and the real cicfw-app with examples/app-demo, playing the part of
 * the runtime. Runs on Linux (test_app_isolation.py, fake graphics) and on QNX (emulator).
 *   harness <cicfw-app> <app dir> [<log root>]   exit code = failed checks
 * With a log root: that of cicfw-app, built with CF_LOG_MAX=4000, and an ECU 12 that answers. */
#include "app/supervisor.h"
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#ifdef __QNXNTO__
#include <spawn.h>
#endif

static int failed, spawns, last_pid;
static pthread_mutex_t state_lock = PTHREAD_MUTEX_INITIALIZER;
static int turn_wanted, leave_wanted, visible, notices, pages, closes, enters;
static char page_title[64], log_text[4096], fixed[64] = "?";
static int refuse_page;
static unsigned form_rows, form_mark = 9;
static const CicFwModuleV1 *module;
static void *self;
static CicFwHostV1 host;
static unsigned slowest;
static volatile int logging = 1;

static unsigned ms(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (unsigned)t.tv_sec * 1000u + (unsigned)(t.tv_nsec / 1000000L);
}
#define TIMED(call) do { unsigned t0_ = ms(); call; t0_ = ms() - t0_; if (t0_ > slowest) slowest = t0_; } while (0)

static void check(int ok, const char *what)
{
    printf("%s %s\n", ok ? "ok  " : "FAIL", what);
    fflush(stdout);
    if (!ok) ++failed;
}

static void h_none(void *c) { (void)c; }
static void h_enter(void *c) { (void)c; ++enters; }
static void h_leave(void *c) { (void)c; pthread_mutex_lock(&state_lock); leave_wanted = 1; pthread_mutex_unlock(&state_lock); }
static void h_message(void *c, const char *t) { (void)c; (void)t; }
static void h_log(void *c, const char *t)
{
    (void)c;
    printf("     log: %s\n", t);
    pthread_mutex_lock(&state_lock);
    strncat(log_text, t, sizeof log_text - strlen(log_text) - 1);
    pthread_mutex_unlock(&state_lock);
}
static int h_parcel(void *c, const void *p, unsigned char *b, unsigned cap)
{ (void)c; memcpy(b, p, cap < 6 ? cap : 6); return 6; }
static int h_page(void *c, const CicFwHmiPageV1 *p)
{
    (void)c;
    if (refuse_page) return -1;
    if (p) { ++pages; snprintf(page_title, sizeof page_title, "%s|%s", p->title, p->button); } else ++closes;
    return 0;
}
static int h_notice(void *c, const CicFwNoticeV1 *n)
{
    (void)c;
    if (n->ms == CICFW_NOTICE_FIXED) snprintf(fixed, sizeof fixed, "%s", n->text);
    else if (!strcmp(n->text, "Hello from an isolated app") && n->ms == 4000) ++notices;
    return 0;
}

static int h_form(void *c, const CicFwHmiRowV1 *r, uint32_t n)
{
    (void)c;
    form_rows = n;
    form_mark = r[8].kind * 2u + r[8].checked;
    return r[0].kind == CICFW_ROW_BUTTON ? 0 : -1;
}

/* Grants what is asked for after 300 ms. taken: the car needs it. */
static volatile uint32_t sound_want, sound_has;
static volatile int taken;
static uint32_t h_sound(void *c, uint32_t want)
{
    static unsigned since;
    (void)c;
    if (want != sound_want) { sound_want = want; sound_has = 0; since = ms(); }
    if (want && !taken && ms() - since > 300) sound_has = want;
    if (taken) sound_has = 0;
    return sound_has == want ? want : 0;
}

static int spawn_app(const char *id, const char *path, char *const argv[], int in, int out)
{
    int pid;
    (void)id;
    ++spawns;
#ifdef __QNXNTO__
    {
        int map[4];
        struct inheritance how;
        memset(&how, 0, sizeof how);
        how.flags = SPAWN_EXPLICIT_SCHED | SPAWN_SETSIGMASK;
        how.policy = SCHED_RR;
        how.param.sched_priority = 10;
        map[0] = in; map[1] = 1; map[2] = 2; map[3] = out;
        pid = spawn(path, 4, map, &how, argv, NULL);
    }
#else
    pid = fork();
    if (!pid) { dup2(in, 0); dup2(out, 3); execv(path, argv); _exit(127); }
#endif
    last_pid = pid;
    return pid;
}
static int is_logging(void) { return logging; }
static void ask_turn(int slot) { (void)slot; pthread_mutex_lock(&state_lock); turn_wanted = 1; pthread_mutex_unlock(&state_lock); }

static void event(uint32_t kind, uint32_t id, const void *p) { TIMED(module->event(self, kind, id, p)); }
static void show(int on) { visible = on; event(CICFW_MOD_EV_VISIBILITY, (uint32_t)on, 0); }

/* The part of requests_poll in runtime.c. */
static void poll_hmi(void)
{
    int turn, leave;
    pthread_mutex_lock(&state_lock);
    turn = turn_wanted; leave = leave_wanted;
    turn_wanted = leave_wanted = 0;
    pthread_mutex_unlock(&state_lock);
    if (turn) event(CF_MOD_EV_TURN, 1, 0);
    if (leave && visible) show(0);
    if (enters && !visible) { show(1); enters = 0; }
    usleep(20000);
}
static void pump(unsigned n) { unsigned t = ms(); while (ms() - t < n) poll_hmi(); }

static int row_is(int row, const char *text)
{
    char rows[CICFW_ROWS_MAX][CICFW_ROW_MAX];
    int n;
    TIMED(n = module->rows(self, rows, CICFW_ROWS_MAX));
    return row < n && !strncmp(rows[row], text, strlen(text));
}
static int wait_row(int row, const char *text, unsigned limit)
{
    unsigned t = ms();
    while (ms() - t < limit) { poll_hmi(); if (row_is(row, text)) return 1; }
    return 0;
}
static int wait_int(const int *v, int value, unsigned limit)
{
    unsigned t = ms();
    while (ms() - t < limit) { poll_hmi(); if (*v == value) return 1; }
    return 0;
}
static int gone(int pid, unsigned limit)
{
    unsigned t = ms();
    while (ms() - t < limit) { if (kill(pid, 0) && errno == ESRCH) return 1; poll_hmi(); }
    return 0;
}
static void pick(int row) { TIMED(module->select(self, row)); }
static void key(unsigned k)
{
    CicFwKeyEventV1 e;
    e.struct_size = sizeof e; e.key = k; e.steps = 1; e.pressed = 1;
    event(CICFW_MOD_EV_KEY, k, &e);
}

/* Bytes of the file; found = it holds the text. */
static long log_size(const char *root, const char *name, const char *text, int *found)
{
    static char b[16384];
    char path[256];
    long n;
    FILE *f;
    snprintf(path, sizeof path, "%s/app-demo/%s", root, name);
    f = fopen(path, "r");
    if (!f) return -1;
    n = (long)fread(b, 1, sizeof b - 1, f);
    fclose(f);
    b[n] = 0;
    if (found) *found = strstr(b, text) && atol(b) > 1000000000L;
    return n;
}

static void check_sound(const char *root)
{
    int found = 0;
    logging = 0; pump(500);
    logging = 1; pump(500);
    event(CICFW_MOD_EV_ACTION, CICFW_HMI_TOOL2, 0); pump(500);
    log_size(root, "plugin.log", "sound: not on this CIC", &found); check(found, "no sound without the capability");
    host.sound = h_sound; host.capabilities |= CICFW_HOST_CAP_SOUND; pump(300);
    event(CICFW_MOD_EV_ACTION, CICFW_HMI_TOOL2, 0); pump(2500);
    log_size(root, "plugin.log", "sound 1: result 0, 10 blocks", &found);
    check(found && !sound_want, "plays once granted and gives it back");
    event(CICFW_MOD_EV_ACTION, CICFW_HMI_TOOL2, 0); pump(800); taken = 1; pump(400); taken = 0; pump(400);
    log_size(root, "plugin.log", "sound 1: result -1", &found); check(found && !sound_want, "stops when the car takes it");
    event(CICFW_MOD_EV_ACTION, CICFW_HMI_TOOL3, 0); pump(2500);
    log_size(root, "plugin.log", "sound 2: result 0, 10 blocks, peak 1000", &found); check(found, "microphone");
    host.sound = 0; host.capabilities = 196;
}

static void check_log(const char *root)
{
    int found = 0, i;
    long n;
    logging = 0; pump(500);
    logging = 1; pump(500);
    pick(4); pump(500);
    log_size(root, "plugin.log", " row 4", &found);
    check(found, "logging switched on while the app runs, lines carry the time");
    log_size(root, "plugin.log", "list on screen", &found);
    check(!found, "no list event while the page is open");
    pick(3); check(wait_row(9, "Engine", 5000), "rows before the page");
    pick(1); pump(300);
    pick(4); check(wait_row(9, "Services", 3000), "rows sent while the page is open");
    pump(1100); event(CICFW_MOD_EV_VISIBILITY, 1, 0); event(CICFW_MOD_EV_VISIBILITY, 0, 0); pump(300);
    log_size(root, "plugin.log", "page in front", &found); check(found, "told that its page is in front");
    log_size(root, "plugin.log", "page covered", &found); check(found, "told that its page is covered");
    event(CICFW_MOD_EV_VISIBILITY, 1, 0); pump(300);
    log_size(root, "plugin.log", "visible 1", &found); check(!found, "no full screen over its BMW page");
    event(CICFW_MOD_EV_FOCUS, 1, 0);
    check(row_is(9, "Engine"), "rows of the list back at once");
    pump(300);
    log_size(root, "plugin.log", "list on screen, features 196", &found);
    check(found, "told about the way back to the list");
    host.capabilities = 4; pump(300);
    refuse_page = 1; pick(1); pump(400); refuse_page = 0;
    {
        char all[4096] = "", path[256];
        FILE *f;
        snprintf(path, sizeof path, "%s/app-demo/plugin.log", root);
        f = fopen(path, "r");
        if (f) { all[fread(all, 1, sizeof all - 1, f)] = 0; fclose(f); }
        {
            const char *first = strstr(all, "list on screen");
            check(first && strstr(first + 1, "list on screen, features 4"), "told about a refused page");
        }
    }
    logging = 0; pump(500);
    n = log_size(root, "plugin.log", "", 0);
    pick(4); pump(500);
    check(n > 0 && log_size(root, "plugin.log", "", 0) == n, "logging switched off while the app runs");
    logging = 1; pump(500);
    for (i = 0; i < 90; ++i) { pick(4); pump(40); }
    pump(1500);
    n = log_size(root, "plugin.log.1", "", 0);
    check(n >= 4000 && n < 9000, "a full log is kept as .1");
    n = log_size(root, "plugin.log", "", 0);
    check(n >= 0 && n < 4000, "a new log follows");
}

int main(int argc, char **argv)
{
    static const unsigned char english[6] = {0, 1, 0, 0, 0, 2};
    CfAppEnv env;
    int pid;
    if (argc != 3 && argc != 4) return 99;
    setvbuf(stdout, 0, _IOLBF, 0);
    env.host_path = argv[1]; env.spawn = spawn_app; env.turn = ask_turn; env.logging = is_logging;
    cf_app_set_env(&env);
    memset(&host, 0, sizeof host);
    host.abi_major = 1; host.struct_size = sizeof host; host.dir = argv[2];
    host.refresh = h_none; host.enter_fullscreen = h_enter; host.leave_fullscreen = h_none;
    host.request_leave_fullscreen = h_leave; host.set_message = h_message; host.log = h_log;
    host.capabilities = 196; host.parcel_bytes = h_parcel; host.hmi_page = h_page; host.hmi_notice = h_notice;
    module = cf_app_module(0, "app-demo", "Isolated Demo", 0);
    if (module->init(&host, &self)) { check(0, "init"); return 1; }
    event(CICFW_MOD_EV_DATA_UPDATE, 238, english);

    check(wait_row(0, "Open the screen", 20000), "starts and sends its rows");
    if (failed) return failed;
    pick(4); check(wait_row(9, "Services: all correct", 5000), "services and compiler ABI");
    pick(2); check(wait_int(&notices, 1, 3000), "notice");
    check(row_is(8, "[  ] A check mark"), "text mark without the BMW ones");
    pick(8); check(wait_row(8, "[x] A check mark", 3000), "text mark ticked");
    host.hmi_form = h_form;
    check(row_is(8, "A check mark") && form_rows == 9 && form_mark == CICFW_ROW_CHECK * 2u + 1u, "BMW check mark");
    check(module->event(self, CICFW_MOD_EV_BACK_POLICY, form_rows, 0) == CICFW_BACK_PROVIDED, "rows with their own Back");
    pick(8); pump(500);
    check(row_is(8, "A check mark") && form_mark == CICFW_ROW_CHECK * 2u, "BMW check mark empty");
    check(module->event(self, CICFW_MOD_EV_BACK_POLICY, form_rows, 0) == 0, "Back row left to CFW");
    pick(4); check(wait_row(9, "Services: all correct", 5000), "status row after it");
    pick(1); check(wait_int(&pages, 1, 3000) && !strcmp(page_title, "Isolated Demo|Close"), "BMW page");
    event(CICFW_MOD_EV_ACTION, CICFW_HMI_BUTTON, 0); check(wait_int(&closes, 1, 3000), "page button");
    event(CICFW_MOD_EV_FOCUS, 1, 0);
    pick(3); check(wait_row(9, argc == 4 ? "Engine: result 0" : "Engine: result", 30000), "job and shared diagnosis");
    if (argc == 4) { check_sound(argv[3]); check_log(argv[3]); }

    pick(0); check(wait_int(&visible, 1, 3000), "full screen");
    pump(1500);
    key(CICFW_KEY_PUSH); check(wait_int(&notices, 2, 4000), "key reaches the app");
    key(CICFW_KEY_BACK); check(wait_int(&visible, 0, 4000), "BACK leaves the screen");
    pump(300);
    check(!kill(last_pid, 0) && row_is(0, "Open the screen"), "background app keeps running");
    pick(0); check(wait_int(&visible, 1, 3000), "full screen again");
    pump(700);
    pid = last_pid;
    kill(pid, SIGKILL);
    check(wait_int(&visible, 0, 3000), "killed on screen: screen given back");
    check(gone(pid, 3000) && wait_row(0, "Open the screen", 20000) && spawns == 2, "restarted once");
    pump(1000); /* the guard of the dead process restores the BMW layers */

    pid = last_pid;
    event(CICFW_MOD_EV_ACTION, CICFW_HMI_TOOL1, 0); pump(300);
    check(!strcmp(fixed, "Fixed text"), "fixed notice");
    closes = 0;
    pick(5); check(gone(pid, 3000), "crash ends only the app");
    check(wait_int(&closes, 1, 2000) && !fixed[0], "crash closes its page and removes its fixed notice");
    check(wait_row(0, "Open the screen", 20000) && spawns == 3, "restarted after the crash");
    pid = last_pid;
    pick(6);
    check(gone(pid, 12000), "hang detected and closed");
    check(wait_row(0, "Open the screen", 20000) && spawns == 4, "restarted after the hang");
    pid = last_pid;
    pick(5);
    check(gone(pid, 3000) && (pump(5000), spawns) == 4 && row_is(0, "Isolated Demo failed"), "gives up after three");
    pick(0); check(wait_int(&visible, 1, 20000) && spawns == 5, "opened again by hand, straight to its screen");
    pump(500);
    key(CICFW_KEY_BACK); wait_int(&visible, 0, 4000);
    pid = last_pid;
    pump(200);
    pick(7); check(gone(pid, 3000) && wait_row(0, "Open Isolated Demo", 2000), "closes itself");
    pump(3000); check(spawns == 5, "a normal end is not restarted");
    pick(0); check(wait_int(&visible, 1, 20000), "opened once more");
    pid = last_pid;
    TIMED(module->shutdown(self));
    check(gone(pid, 4000), "shutdown on screen ends the process");
    pump(500);
    check(!strstr(log_text, "code 4"), "no graphics error");
    printf("slowest HMI call: %u ms\n", slowest);
    check(slowest < 100, "the HMI never waits for the app");
    printf("RESULT %d failed, %d starts\n", failed, spawns);
    return failed;
}
