#include "runtime/autoguard.h"
#include <assert.h>
#include <stdio.h>
#include <unistd.h>
static volatile int stable;
static void on_stable(void) { stable = 1; }
int main(void)
{
    const char *path = "out/host/autostart.fail";
    int i;
    unlink(path);
    assert(!cf_autoguard_blocked(path, 2));
    /* Two boots cut short: the third is blocked. */
    cf_autoguard_begin(path, 60000u, on_stable);
    assert(!cf_autoguard_blocked(path, 2));
    cf_autoguard_begin(path, 60000u, on_stable);
    assert(cf_autoguard_blocked(path, 2) && !stable);
    /* One that lasts clears the count, with nobody else running. */
    unlink(path);
    cf_autoguard_begin(path, 1200u, on_stable);
    assert(access(path, 0) == 0);
    usleep(500000);
    assert(access(path, 0) == 0 && !stable);
    for (i = 0; i < 40 && !stable; ++i) usleep(100000);
    assert(stable && access(path, 0) != 0 && !cf_autoguard_blocked(path, 1));
    puts("autoguard: short boots counted, a stable one clears the count");
    return 0;
}
