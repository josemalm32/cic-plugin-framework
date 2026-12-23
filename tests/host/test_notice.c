#include "runtime/notice.h"
#include <stdio.h>
#include <string.h>

/* cic_hmi.c is linked for its text conversion only. */
void *dlopen(const char *n, int f) { (void)n; (void)f; return 0; }
void *dlsym(void *h, const char *n) { (void)h; (void)n; return 0; }

static int fails;
#define CHECK(c) do { if (!(c)) { printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #c); ++fails; } } while (0)

static int push(const char *text, unsigned ms, unsigned style)
{
    CicFwNoticeV1 n;
    n.struct_size = sizeof n; n.text = text; n.ms = ms; n.style = style;
    return cf_notice_push(&n);
}

int main(void)
{
    CfNotice n;
    CHECK(!cf_notice_due(0));
    CHECK(push("", 5000, 0) == -1 && push("x", 5000, 9) == -1);
    CHECK(push("112 \xc2\xb0""C", 5000, 1) == 0);
    CHECK(push("112 \xc2\xb0""C", 5000, 1) == 0);             /* same text waits once */
    CHECK(push("B", 1, 0) == 0);
    CHECK(cf_notice_due(0));
    CHECK(cf_notice_step(0, 1, &n) == CF_NOTICE_NONE);        /* message of the car on screen */
    CHECK(!cf_notice_due(100) && cf_notice_due(500));
    CHECK(cf_notice_step(500, 0, &n) == CF_NOTICE_SHOW);
    CHECK(n.length == 6 && n.text[4] == 0xb0 && n.ms == 5000 && n.style == 1);
    CHECK(!cf_notice_due(5499) && cf_notice_due(5500));
    CHECK(cf_notice_step(5500, CF_NOTICE_OURS, &n) == CF_NOTICE_HIDE);
    CHECK(cf_notice_due(6000) && cf_notice_step(6000, 0, &n) == CF_NOTICE_SHOW);
    CHECK(n.text[0] == 'B' && n.ms == 2000);
    CHECK(cf_notice_step(8000, 1, &n) == CF_NOTICE_NONE);     /* the car replaced it: never hidden */
    CHECK(!cf_notice_due(20000));
    CHECK(!push("1", 0, 0) && !push("2", 0, 0) && !push("3", 0, 0) && !push("4", 0, 0) && push("5", 0, 0) == -1);
    if (!fails) puts("test_notice OK");
    return fails != 0;
}
