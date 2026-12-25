/* Isolated CFW app: one use of each service of cicfw/app.h, plus a crash and a hang on purpose to
 * see that only this app ends. Build: python cfw.py build --project <copy of this folder> --target sh4 */
#include <cicfw/app.h>
#include <math.h>
#include <stdio.h>
#include <string.h>

enum { ROW_SCREEN, ROW_PAGE, ROW_NOTICE, ROW_CAR, ROW_CHECK, ROW_CRASH, ROW_HANG, ROW_EXIT, ROW_MARK, ROWS };

static CicFwUi *ui;
static lv_obj_t *card, *gauge;
static unsigned opens, seconds;
static uint32_t since;
static CfwCarReply reply; /* written by the job, read by its done callback */
static int car_result, units, marked;

static void show_rows(const char *last)
{
    static const char *const text[ROWS] = {"Open the screen", "Open a BMW page", "Show a notice", "Ask the engine",
                                           "Check the services", "Crash this app", "Hang this app", "Close this app",
                                           "A check mark"};
    CicFwHmiRowV1 rows[ROWS + 1] = {{0}};
    int i;
    for (i = 0; i < ROWS; ++i) rows[i].text = text[i];
    rows[ROW_MARK].kind = CICFW_ROW_CHECK;
    rows[ROW_MARK].checked = marked;
    rows[ROWS].text = last;
    cfw_hmi_own_back(marked); /* only to see both */
    cfw_hmi_form(rows, last ? ROWS + 1 : ROWS);
}

/* ---- job thread ---- */

static void ask_engine(void *unused)
{
    static const uint8_t ident[] = {0x1a, 0x80};
    static const CfwCarStep step = {ident, sizeof ident};
    (void)unused;
    static CfwCarIdent found[CFW_CAR_IDENT_MAX];
    CfwCarReply route;
    int ready = cfw_car_ready(&route);
    cfw_log("route %d, %.*s", ready, (int)route.size, (const char *)route.bytes);
    cfw_lock();
    cfw_unlock();
    units = cfw_car_identify_all(0xef, &step, found, CFW_CAR_IDENT_MAX, 800, 400);
    car_result = cfw_car_query(0x12, &step, 1, 0, 1500, &reply);
}

/* what: CICFW_SOUND_*. One second of a tone, or the level of the microphone. */
static void use_sound(void *what)
{
    static int16_t block[1600]; /* 0.1 s */
    uint32_t kind = (uint32_t)(uintptr_t)what;
    int i, n, rc = -1, peak = 0;
    if (cfw_sound_want(kind)) { cfw_log("sound: not on this CIC"); return; }
    for (i = 0; i < 100 && cfw_sound_have() != kind && !cfw_job_cancelled(); ++i) cfw_sleep_ms(50);
    for (n = 0; n < 10; ++n) {
        if (kind == CICFW_SOUND_VOICE)
            for (i = 0; i < 1600; ++i) block[i] = (int16_t)(6000.0 * sin(i * 6.283185307 * 440.0 / 16000.0));
        rc = kind == CICFW_SOUND_VOICE ? cfw_sound_play(block, 1600) : cfw_sound_record(block, 1600);
        if (rc) break;
        for (i = 0; i < 1600; ++i) if (block[i] > peak) peak = block[i];
    }
    if (!rc && kind == CICFW_SOUND_VOICE) rc = cfw_sound_play(0, 0); /* until it has been heard */
    cfw_sound_want(CICFW_SOUND_NONE);
    cfw_log("sound %u: result %d, %d blocks, peak %d", (unsigned)kind, rc, n, peak);
}

/* ---- app thread ---- */

static void engine_answered(void *unused)
{
    char text[CICFW_ROW_MAX];
    (void)unused;
    snprintf(text, sizeof text, "Engine: result %d, %u bytes, %d units", car_result, (unsigned)reply.size, units);
    cfw_log("%s", text);
    show_rows(text);
}

static int format(char *out, size_t size, const char *how, ...)
{
    va_list a;
    int n;
    va_start(a, how);
    n = vsnprintf(out, size, how, a);
    va_end(a);
    return n;
}

/* Everything that crosses between the two compilers: numbers, floating point, structures, files. */
static int check(void)
{
    char text[96];
    lv_color_t c = lv_color_make(0x12, 0x34, 0x56), mixed;
    lv_area_t area, clipped, other;
    double value;
    int whole;
    format(text, sizeof text, "%d %.3f %s %lld", -7, 2.5, "ok", 5000000000LL);
    if (strcmp(text, "-7 2.500 ok 5000000000")) { cfw_log("check: vsnprintf %s", text); return 1; }
    if (sscanf("12 -0.125", "%d %lf", &whole, &value) != 2 || whole != 12 || value != -0.125) return 2;
    if (fabs(sin(0.5) - 0.479425538604203) > 1e-12 || fabs(pow(2.0, 0.5) - 1.4142135623730951) > 1e-12) return 3;
    mixed = lv_color_mix(c, c, 128);
    if (c.full != 0xff123456u || (mixed.full & 0xffffffu) != 0x123456u) { cfw_log("check: color %08x %08x", (unsigned)c.full, (unsigned)mixed.full); return 4; }
    lv_area_set(&area, 10, 20, 109, 219);
    lv_area_set(&other, 50, 0, 400, 100);
    if (lv_area_get_size(&area) != 100u * 200u || !_lv_area_intersect(&clipped, &area, &other) ||
        clipped.x1 != 50 || clipped.y1 != 20 || clipped.x2 != 109 || clipped.y2 != 100) return 5;
    if (cfw_file_write(CFW_DATA, "check.txt", "abc", 3) || cfw_file_append(CFW_DATA, "check.txt", "def", 3)) return 6;
    if (cfw_file_size(CFW_DATA, "check.txt") != 6 || cfw_file_read(CFW_DATA, "check.txt", 2, text, 3) != 3 ||
        memcmp(text, "cde", 3)) return 7;
    if (cfw_file_remove(CFW_DATA, "check.txt") || cfw_file_size(CFW_DATA, "check.txt") != -1) return 8;
    if (cfw_file_read(CFW_DATA, "../app-demo", 0, text, 3) != -1 || cfw_file_write(CFW_ASSET, "x", "x", 1) != -1) return 9;
    if (cfw_file_size(CFW_ASSET, "plugin.ini") <= 0) return 10;
    if (cfw_car_query(0x12, 0, 0, 0, 0, &reply) != -1) return 11; /* never on the app thread */
    return 0;
}

static int start(void)
{
    cfw_log("%s started, features %u", cfw_app_id(), (unsigned)cfw_hmi_features());
    show_rows(0);
    return 0;
}

static void stop(void) { cfw_log("stopped after %u s", seconds); }

static int open_screen(CicFwUi *created, int width, int height)
{
    static const char *const menu[] = {"Notice", "Reset"};
    ui = created;
    cfw_log("screen %dx%d", width, height);
    if (cicfw_ui_menu(ui, menu, 2)) return -1;
    card = cicfw_ui_card(ui, "Running for", "0", "s", 1);
    gauge = cicfw_ui_gauge(ui, "Sine", -100, 100);
    if (!card || !gauge) return -1;
    lv_obj_set_style_text_font(card, &lv_font_montserrat_20, 0); /* data exported by the host */
    return 0;
}

static void visible(int on) { cfw_log("visible %d, opened %u times", on, opens += on != 0); }

static void action(int what)
{
    if (what != CICFW_UI_ACTIVATE) return;
    if (cicfw_ui_selected(ui) == 0) cfw_hmi_notice("Hello from an isolated app", 4000, 0);
    else seconds = 0;
}

static void tick(uint32_t elapsed)
{
    char text[16];
    since += elapsed;
    if (card) cicfw_ui_gauge_set(gauge, (int)(100.0 * sin(cfw_time_ms() / 500.0)), 1);
    if (since < 1000) return;
    since -= 1000;
    ++seconds;
    if (!card) return;
    snprintf(text, sizeof text, "%u", seconds);
    cicfw_ui_card_set(card, text, "s", 1);
}

static void select_row(int row)
{
    char text[CICFW_ROW_MAX];
    cfw_log("row %d", row);
    if (row == ROW_SCREEN) cfw_hmi_fullscreen(1);
    else if (row == ROW_PAGE) {
        CicFwHmiPageV1 page = {.title = "Isolated Demo", .label = "Page of an isolated app", .button = "Close",
                                .tooltip = {"Fixed notice", "Play a tone", "Microphone level"}};
        cfw_hmi_page(&page);
    } else if (row == ROW_NOTICE) cfw_hmi_notice("Hello from an isolated app", 4000, 0);
    else if (row == ROW_CAR) cfw_job(ask_engine, engine_answered, 0);
    else if (row == ROW_CHECK) {
        int failed = check();
        snprintf(text, sizeof text, failed ? "Services: check %d failed" : "Services: all correct", failed);
        cfw_log("%s", text);
        show_rows(text);
    } else if (row == ROW_MARK) { marked = !marked; show_rows(0); }
    else if (row == ROW_CRASH) *(volatile int *)4 = 1;
    else if (row == ROW_HANG) for (;;) __asm__ volatile("nop");
    else if (row == ROW_EXIT) cfw_exit();
}

static void hmi(uint32_t id)
{
    if (id == CICFW_HMI_BUTTON) cfw_hmi_page(0);
    if (id == CFW_HMI_LIST) cfw_log("list on screen, features %u", (unsigned)cfw_hmi_features());
    if (id == CFW_HMI_SHOWN || id == CFW_HMI_HIDDEN) cfw_log("page %s", id == CFW_HMI_SHOWN ? "in front" : "covered");
    if (id == CICFW_HMI_TOOL2) cfw_job(use_sound, 0, (void *)(uintptr_t)CICFW_SOUND_VOICE);
    if (id == CICFW_HMI_TOOL3) cfw_job(use_sound, 0, (void *)(uintptr_t)CICFW_SOUND_MIC);
    if (id == CICFW_HMI_TOOL1) cfw_hmi_notice("Fixed text", CICFW_NOTICE_FIXED, 0);
}

static void language(uint32_t id) { cfw_log("language %u", (unsigned)id); }

static const CfwApp app = {
    .abi = CFW_APP_ABI, .struct_size = sizeof(CfwApp), .flags = CFW_APP_BACKGROUND,
    .contract = CICFW_UI_CONTRACT,
    .start = start, .stop = stop, .open = open_screen, .visible = visible, .action = action, .tick = tick,
    .select = select_row, .hmi = hmi, .language = language,
};

const CfwApp *cfw_app_query(void) { return &app; }
