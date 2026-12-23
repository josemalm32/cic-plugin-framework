#include "runtime/plugin_ini.h"

static int is_space(char c) { return c == ' ' || c == '\t' || c == '\r'; }
static int is_lower_digit_dash(char c)
{
    return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-';
}
static int is_version_char(char c)
{
    return is_lower_digit_dash(c) || (c >= 'A' && c <= 'Z') || c == '.' || c == '_';
}

static unsigned slen(const char *s)
{
    unsigned n = 0;
    while (s[n])
        ++n;
    return n;
}

static int seq(const char *a, unsigned an, const char *b)
{
    unsigned i;
    for (i = 0; i < an; ++i)
        if (!b[i] || a[i] != b[i])
            return 0;
    return b[an] == 0;
}

/* Copia [v, v+n) a dst (cap incluye el terminador). 0 si no cabe o vacío. */
static int put(char *dst, unsigned cap, const char *v, unsigned n)
{
    unsigned i;
    if (n == 0 || n >= cap)
        return 0;
    for (i = 0; i < n; ++i)
        dst[i] = v[i];
    dst[n] = 0;
    return 1;
}

int cf_id_valid(const char *s)
{
    unsigned i, n = slen(s);
    if (n == 0 || n >= CF_ID_MAX)
        return 0;
    for (i = 0; i < n; ++i)
        if (!is_lower_digit_dash(s[i]))
            return 0;
    return 1;
}

static int version_valid(const char *s)
{
    unsigned i, n = slen(s);
    if (n == 0 || n >= CF_VERSION_MAX)
        return 0;
    for (i = 0; i < n; ++i)
        if (!is_version_char(s[i]))
            return 0;
    return 1;
}

static int name_valid(const char *s)
{
    unsigned i, n = slen(s);
    if (n == 0)
        return 0;
    for (i = 0; i < n; ++i)
        if ((unsigned char)s[i] < 0x20)
            return 0;
    return 1;
}

/* Ruta relativa sin "..": la primera palabra (antes de un espacio) es el archivo. */
static int entry_valid(const char *s)
{
    unsigned i;
    if (s[0] == '/')
        return 0;
    for (i = 0; s[i] && s[i] != ' '; ++i)
        if (s[i] == '.' && s[i + 1] == '.')
            return 0;
    return i > 0;
}

int cf_ini_parse(const char *buf, unsigned len, CfPlugin *out)
{
    CfPlugin p;
    unsigned pos = 0;
    int in_section = 0, seen_section = 0;
    int has_id = 0, has_name = 0, has_ver = 0, has_exec = 0, has_lib = 0;
    char exec[CF_CMD_MAX], lib[CF_CMD_MAX], type[16];

    if (len > CF_INI_MAX)
        return CF_INI_TOO_BIG;
    p.id[0] = p.name[0] = p.version[0] = p.entry[0] = 0;
    p.type = CF_TYPE_EXEC;
    p.min_framework = 0;
    p.autostart = 0;
    exec[0] = lib[0] = 0;
    type[0] = 0;

    while (pos < len) {
        unsigned ls = pos, le, ks, ke, vs, ve, i;
        while (pos < len && buf[pos] != '\n')
            ++pos;
        le = pos;
        if (pos < len)
            ++pos;
        /* comentario: desde ';' o '#' hasta fin de línea */
        for (i = ls; i < le; ++i)
            if (buf[i] == ';' || buf[i] == '#')
                break;
        le = i;
        while (ls < le && is_space(buf[ls]))
            ++ls;
        while (le > ls && is_space(buf[le - 1]))
            --le;
        if (ls == le)
            continue;
        if (buf[ls] == '[') {
            in_section = (le - ls == 8 && seq(buf + ls, 8, "[plugin]"));
            seen_section |= in_section;
            continue;
        }
        if (!in_section)
            continue;
        for (i = ls; i < le && buf[i] != '='; ++i)
            ;
        if (i == le)
            continue; /* línea sin '=': se ignora */
        ks = ls;
        ke = i;
        while (ke > ks && is_space(buf[ke - 1]))
            --ke;
        vs = i + 1;
        ve = le;
        while (vs < ve && is_space(buf[vs]))
            ++vs;

        if (seq(buf + ks, ke - ks, "id"))
            has_id = put(p.id, sizeof p.id, buf + vs, ve - vs) ? 1 : -1;
        else if (seq(buf + ks, ke - ks, "name"))
            has_name = put(p.name, sizeof p.name, buf + vs, ve - vs) ? 1 : -1;
        else if (seq(buf + ks, ke - ks, "version"))
            has_ver = put(p.version, sizeof p.version, buf + vs, ve - vs) ? 1 : -1;
        else if (seq(buf + ks, ke - ks, "exec"))
            has_exec = put(exec, sizeof exec, buf + vs, ve - vs) ? 1 : -1;
        else if (seq(buf + ks, ke - ks, "lib"))
            has_lib = put(lib, sizeof lib, buf + vs, ve - vs) ? 1 : -1;
        else if (seq(buf + ks, ke - ks, "type")) {
            if (!put(type, sizeof type, buf + vs, ve - vs))
                return CF_INI_BAD_TYPE;
        } else if (seq(buf + ks, ke - ks, "autostart")) {
            if (ve - vs != 1 || (buf[vs] != '0' && buf[vs] != '1'))
                return CF_INI_BAD_AUTOSTART;
            p.autostart = buf[vs] == '1';
        } else if (seq(buf + ks, ke - ks, "min_framework")) {
            unsigned v = 0;
            if (vs == ve || ve - vs > 5)
                return CF_INI_BAD_MINFW;
            for (i = vs; i < ve; ++i) {
                if (buf[i] < '0' || buf[i] > '9')
                    return CF_INI_BAD_MINFW;
                v = v * 10 + (unsigned)(buf[i] - '0');
            }
            p.min_framework = v;
        }
    }

    if (!seen_section)
        return CF_INI_NO_SECTION;
    if (has_id != 1 || !cf_id_valid(p.id))
        return CF_INI_BAD_ID;
    if (has_name != 1 || !name_valid(p.name))
        return CF_INI_BAD_NAME;
    if (has_ver != 1 || !version_valid(p.version))
        return CF_INI_BAD_VERSION;
    if (type[0] == 0 || seq(type, slen(type), "exec"))
        p.type = CF_TYPE_EXEC;
    else if (seq(type, slen(type), "native"))
        p.type = CF_TYPE_NATIVE;
    else if (seq(type, slen(type), "app"))
        p.type = CF_TYPE_APP;
    else
        return CF_INI_BAD_TYPE;
    if (p.type == CF_TYPE_EXEC) {
        if (has_exec != 1)
            return CF_INI_NO_ENTRY;
        if (p.autostart)
            return CF_INI_BAD_AUTOSTART; /* solo native y app */
        if (!entry_valid(exec))
            return CF_INI_BAD_ENTRY;
        put(p.entry, sizeof p.entry, exec, slen(exec));
    } else if (p.type == CF_TYPE_APP) {
        put(p.entry, sizeof p.entry, "app.so", 6);
    } else {
        if (has_lib != 1)
            return CF_INI_NO_ENTRY;
        if (!entry_valid(lib))
            return CF_INI_BAD_ENTRY;
        put(p.entry, sizeof p.entry, lib, slen(lib));
    }
    *out = p;
    return CF_INI_OK;
}
