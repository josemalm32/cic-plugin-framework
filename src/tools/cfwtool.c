/*
 * Ayudante del instalador USB (packaging/installer/copie_scr.plain.sh), igual que
 * dspload en el instalador de AA: el CIC no trae cmp ni una orden de reinicio limpio.
 *   cfwtool verify A B   -> 0 si A y B existen y son iguales byte a byte
 *   cfwtool sysreboot    -> sync + sysmgr_reboot() (reinicio limpio del CIC)
 *   cfwtool tmpl IN OUT MENU TITLE NAME -> copia IN a OUT sustituyendo @MENU@,
 *                         @TITLE@ y @NAME@ (entradas por plugin; el CIC no trae sed)
 *   cfwtool setid IN OUT N -> copia IN a OUT con N entre <id> y </id> (conector del manifiesto)
 *   cfwtool connector OUT auto|force FIRST KEEP COUNT DIR... -> lists the connector id of every
 *       plugin in DIR that is not of CFW and writes to OUT the first of COUNT free ids in a row
 *   cfwtool hmibuild FILE  -> escribe el build de HmiMain, p. ej. B0909-500-0920E
 * C89, sin dependencias fuera de libc.
 */
#include <stdio.h>
#include <dirent.h>
#include <errno.h>
#include <sys/stat.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#ifdef __QNXNTO__
#include <sys/sysmgr.h>
#endif

static int verify(const char *a, const char *b)
{
    FILE *fa = fopen(a, "rb"), *fb = fopen(b, "rb");
    char ba[4096], bb[4096];
    int same = fa && fb;
    while (same) {
        size_t na = fread(ba, 1, sizeof ba, fa), nb = fread(bb, 1, sizeof bb, fb);
        if (ferror(fa) || ferror(fb) || na != nb || memcmp(ba, bb, na) != 0)
            same = 0;
        else if (na == 0)
            break;
    }
    if (fa)
        fclose(fa);
    if (fb)
        fclose(fb);
    return same ? 0 : 1;
}

/* One process for the entire USB tree, including nested data files. */
static int verify_tree(const char *src, const char *dst, int depth)
{
    char a[512], b[512];
    DIR *dir;
    struct dirent *entry;
    struct stat st, copy;
    int bad = 0;
    if (depth > 24 || stat(src, &st) || stat(dst, &copy)) return 1;
    if (S_ISREG(st.st_mode))
        return !S_ISREG(copy.st_mode) || verify(src, dst);
    if (!S_ISDIR(st.st_mode) || !S_ISDIR(copy.st_mode)) return 1;
    dir = opendir(src);
    if (!dir) return 1;
    for (;;) {
        const char *name;
        errno = 0;
        entry = readdir(dir);
        if (!entry) { bad = errno != 0; break; }
        name = entry->d_name;
        if (!strcmp(name, ".") || !strcmp(name, "..")) continue;
        if (strlen(src)+strlen(name)+2 > sizeof a ||
            strlen(dst)+strlen(name)+2 > sizeof b) { bad = 1; break; }
        sprintf(a, "%s/%s", src, name);
        sprintf(b, "%s/%s", dst, name);
        if (verify_tree(a, b, depth+1)) {
            fprintf(stderr, "verify failed: %s\n", a);
            bad = 1;
            break;
        }
    }
    closedir(dir);
    return bad;
}

/* TITLE is escaped for an XML attribute; MENU and NAME are checked by the installer. */
static int tmpl(const char *in, const char *out, const char *menu, const char *title,
                const char *name)
{
    static char buf[16384];
    FILE *f = fopen(in, "rb");
    size_t n, i;
    if (!f)
        return 1;
    n = fread(buf, 1, sizeof buf - 1, f);
    fclose(f);
    if (n == sizeof buf - 1)
        return 1;
    buf[n] = 0;
    f = fopen(out, "wb");
    if (!f)
        return 1;
    for (i = 0; i < n; ++i) {
        const char *v = 0;
        size_t k = 0;
        if (!strncmp(buf + i, "@MENU@", 6)) { v = menu; k = 6; }
        else if (!strncmp(buf + i, "@NAME@", 6)) { v = name; k = 6; }
        else if (!strncmp(buf + i, "@TITLE@", 7)) {
            const char *t;
            for (t = title; *t; ++t) {
                if (*t == '&') fputs("&amp;", f);
                else if (*t == '<') fputs("&lt;", f);
                else if (*t == '>') fputs("&gt;", f);
                else if (*t == '"') fputs("&quot;", f);
                else fputc(*t, f);
            }
            i += 6;
            continue;
        }
        if (v) {
            fputs(v, f);
            i += k - 1;
        } else
            fputc(buf[i], f);
    }
    return fclose(f) == 0 ? 0 : 1;
}

static int setid(const char *in, const char *out, const char *id)
{
    static char buf[16384];
    FILE *f = fopen(in, "rb");
    size_t n;
    char *a, *b;
    int ok;
    if (!f)
        return 1;
    n = fread(buf, 1, sizeof buf - 1, f);
    fclose(f);
    buf[n] = 0;
    if (n == sizeof buf - 1 || !*id || strspn(id, "0123456789") != strlen(id) ||
        !(a = strstr(buf, "<id>")) || !(b = strstr(a, "</id>")))
        return 1;
    a += 4;
    f = fopen(out, "wb");
    if (!f)
        return 1;
    ok = fwrite(buf, 1, (size_t)(a - buf), f) == (size_t)(a - buf);
    ok = fputs(id, f) >= 0 && ok;
    ok = fputs(b, f) >= 0 && ok;
    return fclose(f) == 0 && ok ? 0 : 1;
}

/* The id inside <pluginAppConnector>: a manifest may carry others (services). -1 without one. */
static long connector_id(const char *path)
{
    static char buf[16384];
    FILE *f = fopen(path, "rb");
    size_t n;
    char *a, *b, *end;
    long id;
    if (!f)
        return -1;
    n = fread(buf, 1, sizeof buf - 1, f);
    fclose(f);
    buf[n] = 0;
    if (!(a = strstr(buf, "<pluginAppConnector>")) || !(b = strstr(a, "</pluginAppConnector>")))
        return -1;
    *b = 0;
    if (!(a = strstr(a, "<id>")))
        return -1;
    id = strtol(a + 4, &end, 10);
    end += strspn(end, " \t\r\n");
    return end != a + 4 && !strncmp(end, "</id>", 5) && id >= 0 && id < 65536 ? id : -1;
}

#define MAX_PLUGINS 128
#define LAST_ID 254
static struct { char name[64]; long id; } plugin[MAX_PLUGINS];
static int plugins;

static int own_plugin(const char *name)
{
    return !strcmp(name, "CFW") || (name[0] == 'R' && strlen(name) == 3 &&
           (name[1] == '0' || name[1] == '1') && name[2] >= '0' && name[2] <= '9');
}

static void scan_plugins(const char *root)
{
    char path[512], manifest[1024];
    struct dirent *entry, *file;
    DIR *dir = opendir(root), *sub;
    if (!dir)
        return;
    while ((entry = readdir(dir)) != 0) {
        const char *name = entry->d_name;
        if (name[0] == '.' || own_plugin(name) || strlen(root) + strlen(name) + 2 > sizeof path)
            continue;
        sprintf(path, "%s/%s", root, name);
        if (!(sub = opendir(path)))
            continue;
        while ((file = readdir(sub)) != 0) {
            size_t n = strlen(file->d_name);
            long id;
            int i;
            if (n <= 9 || file->d_name[0] == '.' || strcmp(file->d_name + n - 9, ".manifest") ||
                strlen(path) + n + 2 > sizeof manifest)
                continue;
            sprintf(manifest, "%s/%s", path, file->d_name);
            if ((id = connector_id(manifest)) < 0)
                continue;
            for (i = 0; i < plugins; ++i) /* the same plugin in flash and in a profile of the HDD */
                if (plugin[i].id == id && !strncmp(plugin[i].name, name, sizeof plugin[i].name - 1))
                    break;
            if (i < plugins || plugins == MAX_PLUGINS)
                continue;
            strncpy(plugin[plugins].name, name, sizeof plugin[plugins].name - 1);
            plugin[plugins++].id = id;
            printf("PLUGIN_ID %ld %s\n", id, name);
        }
        closedir(sub);
    }
    closedir(dir);
}

/* The first plugin with an id in FIRST..FIRST+COUNT-1, or -1. */
static int id_clash(long first, long count)
{
    int i;
    for (i = 0; i < plugins; ++i)
        if (plugin[i].id >= first && plugin[i].id < first + count)
            return i;
    return -1;
}

static int connector(int argc, char **argv)
{
    int force = !strcmp(argv[3], "force"), i;
    long first = atol(argv[4]), keep = atol(argv[5]), count = atol(argv[6]), id;
    FILE *f;
    for (i = 7; i < argc; ++i)
        scan_plugins(argv[i]);
    id = first;
    if (first > 0 && force) {
        if ((i = id_clash(first, count)) >= 0)
            printf("CONNECTOR_CLASH %ld %s (id set by connector.txt)\n", plugin[i].id, plugin[i].name);
    } else if (first > 0) {
        if (keep > 0)
            id = keep;
        if ((i = id_clash(id, count)) >= 0) {
            printf("CONNECTOR_IN_USE %ld %s\n", plugin[i].id, plugin[i].name);
            for (id = first; id + count - 1 <= LAST_ID && id_clash(id, count) >= 0; ++id)
                ;
            if (id + count - 1 > LAST_ID) {
                printf("CONNECTOR_NO_FREE_RANGE\n");
                return 1; /* Do not install a range known to overlap another plugin. */
            }
        }
    }
    f = fopen(argv[2], "wb");
    if (!f)
        return 1;
    fprintf(f, "%ld\n", id);
    return fclose(f) == 0 ? 0 : 1;
}

/* "Bdddd-ddd-ddddX Build " */
static int is_build(const char *p)
{
    static const char mask[] = "B####-###-####@ Build ";
    int i;
    for (i = 0; mask[i]; ++i) {
        if (mask[i] == '#' ? p[i] < '0' || p[i] > '9'
            : mask[i] == '@' ? p[i] < 'A' || p[i] > 'Z' : p[i] != mask[i])
            return 0;
    }
    return 1;
}

static int hmibuild(const char *path)
{
    enum { LEN = 22 };
    static char buf[65536 + LEN];
    size_t keep = 0, n, i;
    FILE *f = fopen(path, "rb");
    if (!f)
        return 1;
    while ((n = fread(buf + keep, 1, 65536, f)) > 0) {
        n += keep;
        for (i = 0; i + LEN <= n; ++i)
            if (buf[i] == 'B' && is_build(buf + i)) {
                printf("%.15s\n", buf + i);
                fclose(f);
                return 0;
            }
        keep = n < LEN - 1 ? n : LEN - 1;
        memmove(buf, buf + n - keep, keep);
    }
    fclose(f);
    return 1;
}

int main(int argc, char **argv)
{
    if (argc == 5 && !strcmp(argv[1], "setid"))
        return setid(argv[2], argv[3], argv[4]);
    if (argc >= 8 && !strcmp(argv[1], "connector"))
        return connector(argc, argv);
    if (argc == 3 && !strcmp(argv[1], "hmibuild"))
        return hmibuild(argv[2]);
    if (argc == 7 && strcmp(argv[1], "tmpl") == 0) {
        int a;
        for (a = 4; a < 7; ++a) { /* plugin.ini con CRLF */
            size_t n = strlen(argv[a]);
            if (n && argv[a][n - 1] == '\r')
                argv[a][n - 1] = 0;
        }
        return tmpl(argv[2], argv[3], argv[4], argv[5], argv[6]);
    }
    if (argc == 3 && !strcmp(argv[1], "rmdir")) {
        if (rmdir(argv[2]) == 0) return 0;
        perror(argv[2]);
        return 1;
    }
    if (argc == 4 && !strcmp(argv[1], "verify-tree"))
        return verify_tree(argv[2], argv[3], 0);
    if (argc == 2 && !strcmp(argv[1], "sync")) {
#ifdef __QNXNTO__
        sync();
#endif
        return 0;
    }
    if (argc == 4 && strcmp(argv[1], "verify") == 0)
        return verify(argv[2], argv[3]);
    if (argc == 2 && strcmp(argv[1], "sysreboot") == 0) {
#ifdef __QNXNTO__
        sync();
        sleep(1);
        sync();
        return sysmgr_reboot() == 0 ? 0 : 3;
#else
        printf("sysreboot (host: nada)\n");
        return 0;
#endif
    }
    fprintf(stderr, "uso: cfwtool rmdir DIR | verify A B | sysreboot | tmpl IN OUT MENU TITLE NAME | setid IN OUT N | hmibuild FILE\n");
    return 2;
}
