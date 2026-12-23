#include "runtime/language.h"
/* Tests host: plugin.ini, catálogo en disco, menú por páginas y UTF-8 -> UTF-16. */
#include "runtime/plugin_ini.h"
#include "runtime/catalog.h"
#include "runtime/menu.h"
#include "runtime/cic_hmi.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#ifdef _WIN32
#include <direct.h>
#define MKDIR(p) _mkdir(p)
#else
#define MKDIR(p) mkdir(p, 0755)
#endif

/* cic_hmi.c se enlaza para cf_utf8_to_utf16; sin HmiMain no hay símbolos. */
void *dlopen(const char *f, int m) { (void)f; (void)m; return 0; }
void *dlsym(void *h, const char *n) { (void)h; (void)n; return 0; }

static int fails;
#define CHECK(c) do { if (!(c)) { printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #c); ++fails; } } while (0)

static int parse(const char *s, CfPlugin *p) { return cf_ini_parse(s, (unsigned)strlen(s), p); }

static void test_ini(void)
{
    CfPlugin p;
    CHECK(parse("[plugin]\nid=lvgl-demo\nname=Demo LVGL\nversion=1.0.0\nexec=run.sh 15\n", &p) == CF_INI_OK);
    CHECK(strcmp(p.id, "lvgl-demo") == 0 && strcmp(p.name, "Demo LVGL") == 0);
    CHECK(strcmp(p.version, "1.0.0") == 0 && p.type == CF_TYPE_EXEC);
    CHECK(strcmp(p.entry, "run.sh 15") == 0 && p.min_framework == 0);
    /* CRLF, comentarios, espacios, claves desconocidas, native */
    CHECK(parse("; c\r\n[plugin]\r\n id = aa \r\nname=Android Auto ; x\r\nversion=2.0-b\r\n"
                "type=native\r\nlib=libaa.so\r\nfoo=bar\r\nmin_framework=1\r\n", &p) == CF_INI_OK);
    CHECK(strcmp(p.id, "aa") == 0 && strcmp(p.name, "Android Auto") == 0);
    CHECK(p.type == CF_TYPE_NATIVE && strcmp(p.entry, "libaa.so") == 0 && p.min_framework == 1);
    CHECK(parse("id=a\nname=b\nversion=1\nexec=x\n", &p) == CF_INI_NO_SECTION);
    CHECK(parse("[plugin]\nid=Bad\nname=b\nversion=1\nexec=x\n", &p) == CF_INI_BAD_ID);
    CHECK(parse("[plugin]\nid=a\nversion=1\nexec=x\n", &p) == CF_INI_BAD_NAME);
    CHECK(parse("[plugin]\nid=a\nname=b\nversion=1 2\nexec=x\n", &p) == CF_INI_BAD_VERSION);
    CHECK(parse("[plugin]\nid=a\nname=b\nversion=1234567890123456\nexec=x\n", &p) == CF_INI_BAD_VERSION);
    CHECK(parse("[plugin]\nid=a\nname=b\nversion=1\ntype=dll\nexec=x\n", &p) == CF_INI_BAD_TYPE);
    CHECK(parse("[plugin]\nid=a\nname=b\nversion=1\n", &p) == CF_INI_NO_ENTRY);
    CHECK(parse("[plugin]\nid=a\nname=b\nversion=1\ntype=native\nexec=x\n", &p) == CF_INI_NO_ENTRY);
    CHECK(parse("[plugin]\nid=a\nname=b\nversion=1\nexec=/bin/sh\n", &p) == CF_INI_BAD_ENTRY);
    CHECK(parse("[plugin]\nid=a\nname=b\nversion=1\nexec=../x\n", &p) == CF_INI_BAD_ENTRY);
    CHECK(parse("[plugin]\nid=a\nname=b\nversion=1\nexec=x\nmin_framework=1a\n", &p) == CF_INI_BAD_MINFW);
    CHECK(parse("[plugin]\nid=a\nname=b\nversion=1\ntype=native\nlib=a.so\nautostart=1\n", &p) == CF_INI_OK && p.autostart == 1);
    CHECK(parse("[plugin]\nid=a\nname=b\nversion=1\ntype=native\nlib=a.so\n", &p) == CF_INI_OK && p.autostart == 0);
    CHECK(parse("[plugin]\nid=a\nname=b\nversion=1\ntype=native\nlib=a.so\nautostart=si\n", &p) == CF_INI_BAD_AUTOSTART);
    /* Isolated app: the library name is fixed */
    CHECK(parse("[plugin]\nid=a\nname=b\nversion=1\ntype=app\nautostart=1\n", &p) == CF_INI_OK);
    CHECK(p.type == CF_TYPE_APP && strcmp(p.entry, "app.so") == 0 && p.autostart == 1);
    CHECK(parse("[plugin]\nid=a\nname=b\nversion=1\nexec=x\nautostart=1\n", &p) == CF_INI_BAD_AUTOSTART);
    CHECK(parse("[plugin]\nid=a\nname=b\nversion=1\nexec=x\nautostart=0\n", &p) == CF_INI_OK);
    CHECK(parse("[other]\nid=a\n[plugin]\nid=a\nname=b\nversion=1\nexec=x\n", &p) == CF_INI_OK);
}

static void write_file(const char *path, const char *s)
{
    FILE *f = fopen(path, "wb");
    if (!f) { printf("cannot write %s\n", path); exit(2); }
    fputs(s, f);
    fclose(f);
}

static const char *ROOT = "out/host/plugtest";

static void mk(const char *rel)
{
    char p[256];
    sprintf(p, "%s/%s", ROOT, rel);
    MKDIR(p);
}

static void wr(const char *rel, const char *s)
{
    char p[256];
    sprintf(p, "%s/%s", ROOT, rel);
    write_file(p, s);
}

static void test_catalog_and_menu(void)
{
    static CfEntry inst[CF_MAX_ENTRIES], usb[CF_MAX_ENTRIES];
    static char rows[CF_ROWS_MAX][CF_ROW_MAX];
    char apps[256], plugins[256];
    CfMenu m;
    CfCmd c;
    int n, i;

    /* Fixture: árbol en out/host/plugtest (se rehace en cada ejecución). */
    mk("");
    mk("apps"); mk("usb"); mk("usb/plugins");
    mk("apps/demo"); mk("apps/demo/1.0");
    wr("apps/demo/active", "1.0\n");
    wr("apps/demo/1.0/plugin.ini", "[plugin]\nid=demo\nname=Demo\nversion=1.0\nexec=run.sh\n");
    mk("apps/broken"); /* sin active: no se lista */
    mk("apps/stale"); mk("apps/stale/2");
    wr("apps/stale/active", "1\n"); /* active apunta a versión inexistente */
    wr("apps/stale/2/plugin.ini", "[plugin]\nid=stale\nname=S\nversion=2\nexec=x\n");
    mk("usb/plugins/demo");
    wr("usb/plugins/demo/plugin.ini", "[plugin]\nid=demo\nname=Demo\nversion=1.1\nexec=run.sh\n");
    mk("usb/plugins/new-one");
    wr("usb/plugins/new-one/plugin.ini", "[plugin]\nid=new-one\nname=Nuevo\nversion=0.1\nexec=a\n");
    mk("usb/plugins/future");
    wr("usb/plugins/future/plugin.ini",
       "[plugin]\nid=future\nname=Futuro\nversion=9\nexec=a\nmin_framework=7\n");
    mk("usb/plugins/wrongid");
    wr("usb/plugins/wrongid/plugin.ini", "[plugin]\nid=other\nname=X\nversion=1\nexec=a\n");
    mk("usb/plugins/noini");
    wr("usb/plugins/stray.txt", "x");

    sprintf(apps, "%s/apps", ROOT);
    sprintf(plugins, "%s/usb/plugins", ROOT);
    n = cf_scan_installed(apps, inst, CF_MAX_ENTRIES);
    CHECK(n == 1 && strcmp(inst[0].p.id, "demo") == 0);
    i = cf_scan_usb(plugins, usb, CF_MAX_ENTRIES);
    CHECK(i == 5);
    CHECK(cf_scan_usb("out/host/plugtest/none", usb, CF_MAX_ENTRIES) == -1);
    i = cf_scan_usb(plugins, usb, CF_MAX_ENTRIES);

    memset(&m, 0, sizeof m);
    m.installed = inst; m.ninstalled = n; m.usb = usb; m.nusb = i; m.framework_abi = 1;
    {
        int k, seen_update = 0, seen_new = 0, seen_fw = 0, seen_bad = 0;
        for (k = 0; k < i; ++k) {
            int s = cf_usb_state(&usb[k], inst, n, 1);
            if (strcmp(usb[k].folder, "demo") == 0) { CHECK(s == CF_USB_UPDATE); seen_update = 1; }
            if (strcmp(usb[k].folder, "new-one") == 0) { CHECK(s == CF_USB_NEW); seen_new = 1; }
            if (strcmp(usb[k].folder, "future") == 0) { CHECK(s == CF_USB_NEEDS_FW); seen_fw = 1; }
            if (strcmp(usb[k].folder, "wrongid") == 0) {
                CHECK(s == CF_USB_INVALID && usb[k].err == CF_CAT_ID_MISMATCH); seen_bad = 1;
            }
            if (strcmp(usb[k].folder, "noini") == 0)
                CHECK(s == CF_USB_INVALID && usb[k].err == CF_CAT_NO_INI);
        }
        CHECK(seen_update && seen_new && seen_fw && seen_bad);
    }
    {
        unsigned char es[]={0,1,0,0,0,4}, en[]={0,1,0,0,0,2};
        CHECK(cic_language(es,6)==4 && cic_language(en,6)==2 && !cic_language(es,3));
        m.english=1;
        CHECK(cf_menu_rows(&m,rows,CF_ROWS_MAX)==2 && !strcmp(rows[1],"Manage apps"));
        m.english=0;
    }
    /* Apps: instaladas + Gestionar; pulsar una app la abre */
    n = cf_menu_rows(&m, rows, CF_ROWS_MAX);
    CHECK(n == 2 && strcmp(rows[0], "Demo") == 0 && strcmp(rows[1], "Gestionar apps") == 0);
    c = cf_menu_select(&m, 0);
    CHECK(c.kind == CF_CMD_OPEN && c.index == 0 && m.page == CF_PAGE_APPS);
    c = cf_menu_select(&m, 1);
    CHECK(c.kind == CF_CMD_NONE && m.page == CF_PAGE_MANAGE);
    /* Gestionar: nuevas del USB primero (+), luego instaladas (• si hay otra versión).
     * future (requiere CFW 7) e inválidas no salen. */
    n = cf_menu_rows(&m, rows, CF_ROWS_MAX);
    CHECK(n == 3 && strcmp(rows[0], "+ Nuevo") == 0 && strcmp(rows[1], CF_MARK_UPDATE "Demo") == 0);
    CHECK(strcmp(rows[2], CF_BACK_TEXT) == 0);
    c = cf_menu_select(&m, 0);
    for (i = 0; i < m.nusb; ++i)
        if (strcmp(usb[i].folder, "new-one") == 0)
            break;
    CHECK(c.kind == CF_CMD_INSTALL && c.index == i && m.page == CF_PAGE_MANAGE);
    /* Opciones de una instalada con actualización */
    c = cf_menu_select(&m, 1);
    CHECK(c.kind == CF_CMD_NONE && m.page == CF_PAGE_OPTIONS && m.app == 0);
    n = cf_menu_rows(&m, rows, CF_ROWS_MAX);
    CHECK(n == 3 && strcmp(rows[0], "Actualizar a 1.1") == 0 && strcmp(rows[1], "Borrar Demo") == 0);
    CHECK(strcmp(rows[2], CF_BACK_TEXT) == 0);
    c = cf_menu_select(&m, 0);
    CHECK(c.kind == CF_CMD_INSTALL && strcmp(usb[c.index].folder, "demo") == 0);
    CHECK(m.page == CF_PAGE_MANAGE);
    cf_menu_select(&m, 1);
    c = cf_menu_select(&m, 1);
    CHECK(c.kind == CF_CMD_REMOVE && c.index == 0 && m.page == CF_PAGE_MANAGE);
    /* Sin actualización: solo Borrar */
    m.nusb = -1;
    n = cf_menu_rows(&m, rows, CF_ROWS_MAX);
    CHECK(n == 2 && strcmp(rows[0], "Demo") == 0);
    cf_menu_select(&m, 0);
    n = cf_menu_rows(&m, rows, CF_ROWS_MAX);
    CHECK(n == 2 && strcmp(rows[0], "Borrar Demo") == 0);
    c = cf_menu_select(&m, 1); /* Volver: Opciones -> Gestionar */
    CHECK(c.kind == CF_CMD_NONE && m.page == CF_PAGE_MANAGE);
    c = cf_menu_select(&m, 1); /* Volver: Gestionar -> Apps */
    CHECK(c.kind == CF_CMD_NONE && m.page == CF_PAGE_APPS);
    cf_menu_select(&m, 1);
    cf_menu_select(&m, 0);
    c = cf_menu_select(&m, 0);
    CHECK(c.kind == CF_CMD_REMOVE && c.index == 0);
    /* Ocupado: aviso arriba, sin instalar ni borrar */
    m.nusb = cf_scan_usb(plugins, usb, CF_MAX_ENTRIES);
    m.busy = 1;
    m.page = CF_PAGE_MANAGE;
    n = cf_menu_rows(&m, rows, CF_ROWS_MAX);
    CHECK(n == 4 && strncmp(rows[0], "Operaci", 7) == 0 && strcmp(rows[1], "+ Nuevo") == 0);
    c = cf_menu_select(&m, 0);
    CHECK(c.kind == CF_CMD_NONE);
    c = cf_menu_select(&m, 1);
    CHECK(c.kind == CF_CMD_NONE);
    c = cf_menu_select(&m, 2);
    CHECK(m.page == CF_PAGE_OPTIONS);
    c = cf_menu_select(&m, 1);
    CHECK(c.kind == CF_CMD_NONE && m.page == CF_PAGE_MANAGE);
    /* Nada instalado ni USB */
    m.busy = 0; m.ninstalled = 0; m.nusb = -1; m.page = CF_PAGE_APPS;
    n = cf_menu_rows(&m, rows, CF_ROWS_MAX);
    CHECK(n == 1 && strcmp(rows[0], "Gestionar apps") == 0);
    cf_menu_select(&m, 0);
    n = cf_menu_rows(&m, rows, CF_ROWS_MAX);
    CHECK(n == 1 && strcmp(rows[0], CF_BACK_TEXT) == 0);
    c = cf_menu_select(&m, 0);
    CHECK(c.kind == CF_CMD_NONE && m.page == CF_PAGE_APPS);
    /* App borrada mientras se veían sus opciones */
    m.page = CF_PAGE_OPTIONS; m.app = 0;
    cf_menu_fix(&m);
    CHECK(m.page == CF_PAGE_MANAGE);
    c = cf_menu_select(&m, -1);
    CHECK(c.kind == CF_CMD_NONE);
    /* Reinicio pendiente (native nuevo/actualizado): fila antes de Gestionar + confirmar */
    m.page = CF_PAGE_APPS; m.restart = 1;
    n = cf_menu_rows(&m, rows, CF_ROWS_MAX);
    CHECK(n == 2 && strcmp(rows[0], CF_RESTART_TEXT) == 0 && strcmp(rows[1], "Gestionar apps") == 0);
    c = cf_menu_select(&m, 0);
    CHECK(c.kind == CF_CMD_NONE && m.page == CF_PAGE_RESTART);
    n = cf_menu_rows(&m, rows, CF_ROWS_MAX);
    CHECK(n == 2 && strcmp(rows[0], "Reiniciar ahora") == 0 && strcmp(rows[1], CF_BACK_TEXT) == 0);
    c = cf_menu_select(&m, 1);
    CHECK(c.kind == CF_CMD_NONE && m.page == CF_PAGE_APPS);
    cf_menu_select(&m, 0);
    c = cf_menu_select(&m, 0);
    CHECK(c.kind == CF_CMD_RESTART && m.page == CF_PAGE_APPS);
    c = cf_menu_select(&m, 1);
    CHECK(c.kind == CF_CMD_NONE && m.page == CF_PAGE_MANAGE);
    m.restart = 0;
    /* Instalada que pide un CFW más nuevo (bajada de framework): se marca y no se abre */
    {
        CfEntry one[1];
        CfMenu k;
        memset(one, 0, sizeof one);
        strcpy(one[0].p.id, "fut");
        strcpy(one[0].p.name, "Futura");
        one[0].p.min_framework = 3;
        memset(&k, 0, sizeof k);
        k.installed = one; k.ninstalled = 1; k.nusb = -1; k.framework_abi = 2;
        n = cf_menu_rows(&k, rows, CF_ROWS_MAX);
        CHECK(n == 2 && strcmp(rows[0], "Futura (requiere CFW 3)") == 0);
        c = cf_menu_select(&k, 0);
        CHECK(c.kind == CF_CMD_NEEDS_FW && c.index == 0 && k.page == CF_PAGE_APPS);
        k.framework_abi = 3;
        n = cf_menu_rows(&k, rows, CF_ROWS_MAX);
        CHECK(strcmp(rows[0], "Futura") == 0);
        c = cf_menu_select(&k, 0);
        CHECK(c.kind == CF_CMD_OPEN);
    }
}

static void test_utf8(void)
{
    unsigned short w[8];
    CHECK(cf_utf8_to_utf16("\xc2\xab V", w, 8) == 3 && w[0] == 0xab && w[2] == 'V');
    CHECK(cf_utf8_to_utf16("\xe2\x82\xac", w, 8) == 1 && w[0] == 0x20ac);
    CHECK(cf_utf8_to_utf16("\xff" "a", w, 8) == 2 && w[0] == '?');
    CHECK(cf_utf8_to_utf16("abcdefghij", w, 4) == 3 && w[3] == 0);
    CHECK(cf_hmi_init((void *)1) != 0); /* sin HmiMain: no listo */
}

int main(void)
{
    test_ini();
    test_catalog_and_menu();
    test_utf8();
    if (fails)
        return 1;
    printf("test_plugins OK\n");
    return 0;
}
