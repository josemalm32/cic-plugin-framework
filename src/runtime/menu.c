#include "runtime/menu.h"

#include <string.h>

static void set(char *dst, const char *a, const char *b)
{
    unsigned n = 0, i;
    for (i = 0; a && a[i] && n + 1 < CF_ROW_MAX; ++i)
        dst[n++] = a[i];
    for (i = 0; b && b[i] && n + 1 < CF_ROW_MAX; ++i)
        dst[n++] = b[i];
    dst[n] = 0;
}

/* " (requiere CFW N)" */
static void needs_text(char *dst, unsigned v, int english)
{
    char d[11];
    int n = 0;
    strcpy(dst, english ? " (requires CFW " : " (requiere CFW ");
    do {
        d[n++] = (char)('0' + v % 10);
        v /= 10;
    } while (v);
    dst += strlen(dst);
    while (n)
        *dst++ = d[--n];
    *dst++ = ')';
    *dst = 0;
}

int cf_menu_needs_fw(const CfMenu *m, int i)
{
    return i >= 0 && i < m->ninstalled && m->installed[i].p.min_framework > m->framework_abi;
}

static int usb_state(const CfMenu *m, int u)
{
    return cf_usb_state(&m->usb[u], m->installed, m->ninstalled, m->framework_abi);
}

int cf_menu_update_for(const CfMenu *m, int i)
{
    int u;
    if (i < 0 || i >= m->ninstalled)
        return -1;
    for (u = 0; u < m->nusb; ++u)
        if (usb_state(m, u) == CF_USB_UPDATE &&
            strcmp(m->usb[u].p.id, m->installed[i].p.id) == 0)
            return u;
    return -1;
}

/* Gestionar: fila k -> entrada. Devuelve 1 si es USB nueva (*idx = usb), 0 si
 * instalada (*idx = instalado), -1 si no existe. Con busy, la fila 0 es el aviso. */
static int manage_item(const CfMenu *m, int row, int *idx)
{
    int u;
    if (m->busy) {
        if (row == 0)
            return -1;
        --row;
    }
    for (u = 0; u < m->nusb; ++u)
        if (usb_state(m, u) == CF_USB_NEW) {
            if (row == 0) {
                *idx = u;
                return 1;
            }
            --row;
        }
    if (row >= 0 && row < m->ninstalled) {
        *idx = row;
        return 0;
    }
    return -1;
}

/* Filas de Gestionar: [aviso] + nuevas + instaladas + Volver. */
static int cf_menu_rows_count_manage(const CfMenu *m)
{
    int u, n = m->busy ? 1 : 0;
    for (u = 0; u < m->nusb; ++u)
        if (usb_state(m, u) == CF_USB_NEW)
            ++n;
    return n + m->ninstalled + 1;
}

void cf_menu_fix(CfMenu *m)
{
    if (m->page == CF_PAGE_OPTIONS && (m->app < 0 || m->app >= m->ninstalled))
        m->page = CF_PAGE_MANAGE;
}

int cf_menu_rows(const CfMenu *m, char rows[][CF_ROW_MAX], int max)
{
    int n = 0, i;
    if (max < 3)
        return 0;
    if (m->page == CF_PAGE_OPTIONS && m->app >= 0 && m->app < m->ninstalled) {
        int u = cf_menu_update_for(m, m->app);
#ifdef CF_ROUTES
        if (max < 4) return 0;
        set(rows[n++], m->english ? "Open " : "Abrir ", m->installed[m->app].p.name);
#endif
        if (u >= 0)
            set(rows[n++], m->english ? "Update to " : "Actualizar a ", m->usb[u].p.version);
        set(rows[n++], m->english ? "Remove " : "Borrar ", m->installed[m->app].p.name);
        set(rows[n++], m->english ? "« Back" : CF_BACK_TEXT, 0);
        return n;
    }
    if (m->page == CF_PAGE_MANAGE) {
        if (m->busy)
            set(rows[n++], m->english ? "Working..." : "Operaci\xc3\xb3n en curso...", 0);
        for (i = 0; i < m->nusb && n < max - 1; ++i)
            if (usb_state(m, i) == CF_USB_NEW)
                set(rows[n++], CF_MARK_NEW, m->usb[i].p.name);
        for (i = 0; i < m->ninstalled && n < max - 1; ++i)
            set(rows[n++], cf_menu_update_for(m, i) >= 0 ? CF_MARK_UPDATE : 0,
                m->installed[i].p.name);
        set(rows[n++], m->english ? "« Back" : CF_BACK_TEXT, 0);
        return n;
    }
    if (m->page == CF_PAGE_RESTART) {
        set(rows[n++], m->english ? "Restart now" : "Reiniciar ahora", 0);
        set(rows[n++], m->english ? "« Back" : CF_BACK_TEXT, 0);
        return n;
    }
#ifdef CF_ROUTES
    if (m->target && *m->target) {
        if (strcmp(m->target, "@settings") == 0) {
            set(rows[n++], m->english ? "Install and manage apps" : "Instalar y gestionar apps", 0);
            if (m->restart)
                set(rows[n++], m->english ? "Restart CIC (apply changes)" : CF_RESTART_TEXT, 0);
            set(rows[n++], m->english ? (m->logging ? "Logging: On" : "Logging: Off")
                                      : (m->logging ? "Registros: activados" : "Registros: desactivados"), 0);
        } else {
            for (i = 0; i < m->ninstalled; ++i)
                if (!strcmp(m->installed[i].p.id, m->target)) {
                    set(rows[n++], m->english ? "Open " : "Abrir ", m->installed[i].p.name);
                    return n;
                }
            if (m->busy)
                set(rows[n++], m->english ? "Working..." : "Operaci\xc3\xb3n en curso...", 0);
            else
                set(rows[n++], m->english ? "Not installed. See Settings > CFW" : "No instalada. Ver Ajustes CFW", 0);
        }
        return n;
    }
#endif
    for (i = 0; i < m->ninstalled && n < max - 2; ++i) {
        char need[32];
        need[0] = 0;
        if (cf_menu_needs_fw(m, i))
            needs_text(need, m->installed[i].p.min_framework,m->english);
        set(rows[n++], m->installed[i].p.name, need);
    }
#ifdef CF_ROUTES
    if (!n) set(rows[n++], m->english ? "See Settings > CFW" : "Ver Ajustes CFW", 0);
#else
    if (m->restart)
        set(rows[n++], m->english ? "Restart CIC (apply changes)" : CF_RESTART_TEXT, 0);
    set(rows[n++], m->english ? "Manage apps" : "Gestionar apps", 0);
#endif
    return n;
}

CfCmd cf_menu_select(CfMenu *m, int row)
{
    CfCmd c;
    int idx = -1, kind;
    c.kind = CF_CMD_NONE;
    c.index = -1;
    cf_menu_fix(m);
#ifdef CF_ROUTES
    if ((m->busy && m->page == CF_PAGE_RESTART) || (m->page != CF_PAGE_APPS &&
        (!m->target || strcmp(m->target, "@settings")))) return c;
#endif
    if (row < 0)
        return c;
    if (m->page == CF_PAGE_APPS) {
#ifdef CF_ROUTES
        if (m->target && *m->target) {
            int i;
            if (!strcmp(m->target, "@settings")) {
                if (row == (m->restart ? 2 : 1)) c.kind = CF_CMD_LOGGING;
                if (!row) m->page = CF_PAGE_MANAGE;
                if (row == 1 && m->restart && !m->busy) m->page = CF_PAGE_RESTART;
                return c;
            }
            if (row) return c;
            for (i = 0; i < m->ninstalled; ++i)
                if (!strcmp(m->installed[i].p.id, m->target)) break;
            c.index = -1;
            row = i;
        }
        if (row >= m->ninstalled) return c;
#endif
        if (row < m->ninstalled) {
            c.kind = cf_menu_needs_fw(m, row) ? CF_CMD_NEEDS_FW : CF_CMD_OPEN;
            c.index = row;
        } else if (m->restart && row == m->ninstalled) {
            m->page = CF_PAGE_RESTART;
        } else if (row == m->ninstalled + (m->restart ? 1 : 0)) {
            m->page = CF_PAGE_MANAGE;
        }
        return c;
    }
    if (m->page == CF_PAGE_RESTART) {
        if (row == 0)
            c.kind = CF_CMD_RESTART;
        m->page = CF_PAGE_APPS; /* también "« Volver" */
        return c;
    }
    if (m->page == CF_PAGE_MANAGE) {
        kind = manage_item(m, row, &idx);
        if (kind < 0 && row == cf_menu_rows_count_manage(m) - 1) {
            m->page = CF_PAGE_APPS;
        } else if (kind == 1 && !m->busy) {
            c.kind = CF_CMD_INSTALL;
            c.index = idx;
        } else if (kind == 0) {
            m->page = CF_PAGE_OPTIONS;
            m->app = idx;
        }
        return c;
    }
    /* Opciones: [Actualizar] Borrar; tras elegir se vuelve a Gestionar. */
    {
        int u = cf_menu_update_for(m, m->app);
#ifdef CF_ROUTES
        if (row == 0) {
            if (!m->busy) {
                c.kind = cf_menu_needs_fw(m, m->app) ? CF_CMD_NEEDS_FW : CF_CMD_OPEN;
                c.index = m->app;
            }
            return c;
        }
        --row;
#endif
        if (u < 0)
            ++row; /* sin "Actualizar": la fila 0 es Borrar */
        if (!m->busy && row == 0) {
            c.kind = CF_CMD_INSTALL;
            c.index = u;
        } else if (!m->busy && row == 1) {
            c.kind = CF_CMD_REMOVE;
            c.index = m->app;
        }
        m->page = CF_PAGE_MANAGE; /* también "« Volver" (fila 2) */
    }
    return c;
}

#ifdef CF_ROUTES
CfCmd cf_menu_direct(const CfMenu *m)
{
    CfCmd c = { CF_CMD_NONE, -1 };
    int i;
    if (m->page != CF_PAGE_APPS || !m->target || !*m->target || *m->target == '@')
        return c;
    for (i = 0; i < m->ninstalled; ++i) {
        if (strcmp(m->installed[i].p.id, m->target)) continue;
        if (cf_menu_needs_fw(m, i)) c.kind = CF_CMD_NEEDS_FW;
        else if (m->installed[i].p.type != CF_TYPE_EXEC) c.kind = CF_CMD_OPEN;
        if (c.kind != CF_CMD_NONE) c.index = i;
        break;
    }
    return c;
}
#endif
