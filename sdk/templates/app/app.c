/* @PLUGIN_NAME@: isolated CFW app. API: include/cicfw/app.h, guide: docs/apps.md. */
#include <cicfw/app.h>
#include <stdio.h>

static CicFwUi *screen;
static lv_obj_t *card;
static CfwCarReply reply; /* written by the job, read once it is done */
static int result, waiting;

/* Job thread: may block, must not touch LVGL. Raw value 0005 of a KWP DDE. */
static void ask(void *unused)
{
    static const uint8_t request[] = {0x2c, 0x10, 0x00, 0x05};
    static const CfwCarStep step = {request, sizeof request};
    (void)unused;
    result = cfw_car_query(0x12, &step, 1, 200, 1000, &reply);
}

/* App thread again. */
static void answered(void *unused)
{
    char text[16];
    int ok = result == 0 && reply.size >= 4;
    (void)unused;
    waiting = 0;
    if (!card) return;
    snprintf(text, sizeof text, "%u", ok ? (reply.bytes[2] << 8 | reply.bytes[3]) : 0u);
    cicfw_ui_card_set(card, ok ? text : "--", "raw", ok);
}

static int open_screen(CicFwUi *ui, int width, int height)
{
    static const char *const menu[] = {"Refresh", "About"};
    (void)width; (void)height;
    screen = ui;
    if (cicfw_ui_menu(ui, menu, 2)) return -1;
    card = cicfw_ui_card(ui, "Engine 0005", "--", "raw", 0);
    return card ? 0 : -1;
}

static void action(int what)
{
    if (what != CICFW_UI_ACTIVATE) return;
    if (cicfw_ui_selected(screen) == 0) {
        if (!waiting && !cfw_job(ask, answered, 0)) waiting = 1;
    } else cicfw_ui_status(screen, "@PLUGIN_NAME@ 0.1.0");
}

static const CfwApp app = {
    .abi = CFW_APP_ABI,
    .struct_size = sizeof(CfwApp),
    .contract = CICFW_UI_CONTRACT,
    .open = open_screen,
    .action = action,
};

const CfwApp *cfw_app_query(void) { return &app; }
