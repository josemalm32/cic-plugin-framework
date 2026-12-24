/* Test client: diagc_tool <port> <repeat> <pause-ms> <max-age> <timeout> <ecu-hex> <hex>[+<hex>...] [b|a|o]   b = background, o = open, a = identify all */
#include "cicfw/diagc.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef _WIN32
#include <windows.h>
#define nap(ms) Sleep(ms)
#else
#include <unistd.h>
#define nap(ms) usleep((ms) * 1000u)
#endif
int main(int argc, char **argv)
{
    static unsigned char raw[3][128];
    CicFwDiagStep st[3];
    CicFwDiagClient c;
    CicFwDiagReply r;
    unsigned n = 0, i, k, v;
    char *p;
    if (argc != 8 && argc != 9) return 64;
    for (p = strtok(argv[7], "+"); p && n < 3; p = strtok(0, "+"), ++n) {
        for (k = 0; p[2 * k]; ++k) { sscanf(p + 2 * k, "%2x", &v); raw[n][k] = (unsigned char)v; }
        st[n].bytes = raw[n]; st[n].size = k;
    }
    cicfw_diagc_init(&c);
    c.port = (unsigned)atoi(argv[1]);
    c.path = 0;
    c.background = argc == 9 && argv[8][0] == 'b';
    if (argc == 9 && argv[8][0] == 'o') {
        int rc = cicfw_diagc_ready(&c, &r);
        printf("rc=%d nrc=%02X %.*s\n", rc, r.nrc, (int)r.size, (char *)r.bytes);
        cicfw_diagc_close(&c);
        return 0;
    }
    if (argc == 9 && argv[8][0] == 'a') { /* identify all: max-age is idle_ms */
        static CicFwDiagIdent all[CICFW_DIAGC_ALL_MAX];
        int found = cicfw_diagc_identify_all(&c, (unsigned)strtoul(argv[6], 0, 16), raw[0], st[0].size, all,
                                             CICFW_DIAGC_ALL_MAX, (unsigned)atoi(argv[5]), (unsigned)atoi(argv[4]));
        printf("rc=%d", found);
        for (i = 0; (int)i < found; ++i) {
            printf(" %02X:", all[i].source);
            for (k = 0; k < all[i].size; ++k) printf("%02X", all[i].bytes[k]);
        }
        printf("\n");
        cicfw_diagc_close(&c);
        return 0;
    }
    for (i = 0; i < (unsigned)atoi(argv[2]); ++i) {
        int rc = cicfw_diagc_query(&c, (unsigned)strtoul(argv[6], 0, 16), st, n,
                                   (unsigned)atoi(argv[4]), (unsigned)atoi(argv[5]), &r);
        printf("rc=%d nrc=%02X cached=%u data=", rc, r.nrc, r.cached);
        if (rc < 0) { printf("%.*s\n", (int)r.size, (char *)r.bytes); continue; }
        for (k = 0; k < r.size; ++k) printf("%02X", r.bytes[k]);
        printf("\n");
        fflush(stdout);
        nap((unsigned)atoi(argv[3]));
    }
    cicfw_diagc_close(&c);
    return 0;
}
