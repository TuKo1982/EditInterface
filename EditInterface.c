/*
** EditInterface.c - Roadshow network interface editor (AmigaOS 3.x, MUI 3.8)
** Compiler : GCC 6.5 (m68k-amigaos)
** Build    : make   (see Makefile)
**
** EditInterface <interface name or file>: its window (General and Advanced tabs, Save and Cancel) on the interface
** file (DEVS:NetInterfaces/<name>, or the path given), DEVS:Internet/routes and DEVS:Internet/name_resolution, with
** the live DHCP values from ShowNetStatus.
**
** The program, the NetIfManager program and the UniPrefs NetIfManager module are kept in sync: the blocks between
** the "shared P1/P2" markers are the module's as they are (UniPrefs tools/sync_apps.py copies and checks them), and
** EIF_VERSION (in P1) is this program's version.
**
** EditInterface 1.2 bugs fixed: 1 Save dropped every line it does not know (other keywords of the interface file,
** other routes, other name_resolution lines, a 4th nameserver): kept, after the known ones; 2 lines over 511
** characters were read in pieces (whole lines now); 3 a failed write (fclose) was not detected (checked now).
*/

#include <stdarg.h>
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include <exec/types.h>
#include <exec/memory.h>
#include <dos/dos.h>
#include <dos/dostags.h>
#include <intuition/intuition.h>
#include <libraries/gadtools.h>
#include <libraries/mui.h>
#include <utility/hooks.h>
#include <proto/exec.h>
#include <proto/dos.h>
#include <proto/intuition.h>
#include <proto/muimaster.h>
#include <proto/utility.h>
#include <clib/alib_protos.h>

#ifndef MAKE_ID
#define MAKE_ID(a,b,c,d) ((ULONG)(a)<<24|(ULONG)(b)<<16|(ULONG)(c)<<8|(ULONG)(d))
#endif

struct Library *MUIMasterBase = NULL;

/* ---- what the module gets from the UniPrefs SDK (kit.h, io.h) ---------------------------------------------- */

typedef unsigned char u8;
typedef unsigned int  u32;

#define HOOK(name) static LONG name(register struct Hook *h __asm("a0"), register Object *o __asm("a2"), \
                                    register ULONG *args __asm("a1"))
#define HOOKDEF(var, fn) static struct Hook var = { { NULL, NULL }, (APTR)fn, NULL, NULL }

static Object *app, *win;                 /* win: no main window here, the editor's window is the program's */

/* the whole file into a malloc'd buffer; 1 = ok */
static int io_load(const char *path, u8 **buf, u32 *len)
{
    BPTR fh = Open((STRPTR)path, MODE_OLDFILE);
    LONG size, got;
    if (!fh) return 0;
    Seek(fh, 0, OFFSET_END);
    size = Seek(fh, 0, OFFSET_BEGINNING);
    if (size < 0) { Close(fh); return 0; }
    *buf = malloc(size ? size : 1);
    if (!*buf) { Close(fh); return 0; }
    got = size ? Read(fh, *buf, size) : 0;
    Close(fh);
    if (got != size) { free(*buf); return 0; }
    *len = (u32)size;
    return 1;
}

#define PATH_DEVS "DEVS:NetInterfaces"

/* ==== shared P1 EditInterface core (UniPrefs module, NetIfManager, EditInterface): begin */

/* ---- EditInterface's reader and writer (pure: tested on the PC) ---------------------------------------------- */

#define EIF_VERSION "1.3"                /* the EditInterface program this code is in step with: its About, the header */
#define EIF_VER  "EditInterface " EIF_VERSION   /* the header line written (1.2 wrote 1.2) */
#define EIF_STR  256                     /* MAX_STR */
#define EIF_KEEP 2048                    /* the lines kept of one file */

enum { EIF_STATIC, EIF_DHCP, EIF_AUTO, EIF_FASTAUTO };
enum { EIF_FLT_NONE, EIF_FLT_LOCAL, EIF_FLT_IPANDARP, EIF_FLT_EVERYTHING };

typedef struct {                          /* struct InterfaceConfig and struct NetworkConfig */
    char device[EIF_STR];
    long unit;
    char address[EIF_STR], netmask[EIF_STR];
    int configure, debug;
    long ipreq, wreq;
    int filter, initdelay;
    char gateway[EIF_STR], dns[3][EIF_STR], domain[EIF_STR];
    int live;                             /* g_IsLive */
    char keep_if[EIF_KEEP], keep_rt[EIF_KEEP], keep_ns[EIF_KEEP];   /* bug 1: the lines it does not know */
} EifCfg;

static int eif_ieq(const char *a, const char *b)          /* stricmp() == 0 */
{
    for (; *a && *b; a++, b++) {
        char x = *a, y = *b;
        if (x >= 'A' && x <= 'Z') x = (char)(x + 32);
        if (y >= 'A' && y <= 'Z') y = (char)(y + 32);
        if (x != y) return 0;
    }
    return !*a && !*b;
}

static int eif_ineq(const char *a, const char *b, int n)  /* strnicmp(a, b, n) == 0 */
{
    for (; n > 0; n--, a++, b++) {
        char x = *a, y = *b;
        if (x >= 'A' && x <= 'Z') x = (char)(x + 32);
        if (y >= 'A' && y <= 'Z') y = (char)(y + 32);
        if (x != y) return 0;
        if (!x) return 1;
    }
    return 1;
}

static char *eif_trim(char *s)                            /* TrimString */
{
    char *end;
    while (*s == ' ' || *s == '\t') s++;
    if (!*s) return s;
    end = s + strlen(s) - 1;
    while (end > s && (*end == ' ' || *end == '\t' || *end == '\n' || *end == '\r')) end--;
    end[1] = 0;
    return s;
}

static void eif_cpy(char *d, const char *s)               /* strncpy(d, s, MAX_STR - 1) on a zeroed field */
{
    strncpy(d, s, EIF_STR - 1);
    d[EIF_STR - 1] = 0;
}

static long eif_atol(const char *s)
{
    return strtol(s, NULL, 10);
}

/* the next line of b (whole, bug 2) into line; 0 = none left */
static int eif_line(const u8 *b, u32 len, u32 *pos, char *line, int size)
{
    int k = 0;
    if (*pos >= len) return 0;
    while (*pos < len && b[*pos] != '\n') {
        if (k < size - 1) line[k++] = (char)b[*pos];
        (*pos)++;
    }
    if (*pos < len) (*pos)++;
    line[k] = 0;
    return 1;
}

static void eif_keep(char *keep, const char *line)       /* bug 1: the line kept as it was (trimmed) */
{
    size_t l = strlen(keep), n = strlen(line);
    if (l + n + 2 > EIF_KEEP) return;
    memcpy(keep + l, line, n);
    keep[l + n] = '\n';
    keep[l + n + 1] = 0;
}

/* ParseConfigFile's defaults */
void eif_defaults(EifCfg *c)
{
    memset(c, 0, sizeof *c);
    c->ipreq = c->wreq = 32;
}

/* ParseConfigFile: the interface file */
void eif_parse_if(EifCfg *c, const u8 *b, u32 len)
{
    char line[512], *key, *value, *eq;
    u32 pos = 0;
    while (eif_line(b, len, &pos, line, sizeof line)) {
        key = eif_trim(line);
        if (!*key) continue;
        if (*key == '#') {                                /* only #address= and #netmask= */
            char *ck = eif_trim(key + 1), *ceq = strchr(ck, '=');
            if (ceq) {
                *ceq = 0;
                ck = eif_trim(ck);
                if (eif_ieq(ck, "address") && !c->address[0]) eif_cpy(c->address, eif_trim(ceq + 1));
                else if (eif_ieq(ck, "netmask") && !c->netmask[0]) eif_cpy(c->netmask, eif_trim(ceq + 1));
            }
            continue;
        }
        if (!(eq = strchr(key, '='))) { eif_keep(c->keep_if, key); continue; }
        {
            char whole[512];
            strcpy(whole, key);
            *eq = 0;
            value = eif_trim(eq + 1);
            key = eif_trim(key);
            if (eif_ieq(key, "device")) eif_cpy(c->device, value);
            else if (eif_ieq(key, "unit")) c->unit = eif_atol(value);
            else if (eif_ieq(key, "address")) eif_cpy(c->address, value);
            else if (eif_ieq(key, "netmask")) eif_cpy(c->netmask, value);
            else if (eif_ieq(key, "configure")) {
                if (eif_ieq(value, "dhcp")) c->configure = EIF_DHCP;
                else if (eif_ieq(value, "auto")) c->configure = EIF_AUTO;
                else if (eif_ieq(value, "fastauto")) c->configure = EIF_FASTAUTO;
            } else if (eif_ieq(key, "debug")) c->debug = eif_ieq(value, "yes");
            else if (eif_ieq(key, "iprequests")) c->ipreq = eif_atol(value);
            else if (eif_ieq(key, "writerequests")) c->wreq = eif_atol(value);
            else if (eif_ieq(key, "filter")) {
                if (eif_ieq(value, "local")) c->filter = EIF_FLT_LOCAL;
                else if (eif_ieq(value, "ipandarp")) c->filter = EIF_FLT_IPANDARP;
                else if (eif_ieq(value, "everything")) c->filter = EIF_FLT_EVERYTHING;
            } else if (eif_ieq(key, "requiresinitdelay")) c->initdelay = eif_ieq(value, "yes");
            else eif_keep(c->keep_if, whole);
        }
    }
}

/* ParseRoutesFile: the first DEFAULT line */
void eif_parse_routes(EifCfg *c, const u8 *b, u32 len)
{
    char line[512], *p;
    u32 pos = 0;
    int got = 0;
    c->gateway[0] = 0;
    c->keep_rt[0] = 0;
    while (eif_line(b, len, &pos, line, sizeof line)) {
        p = eif_trim(line);
        if (!*p || *p == '#') continue;
        if (!got && eif_ineq(p, "DEFAULT", 7) && (p[7] == ' ' || p[7] == '\t')) {
            eif_cpy(c->gateway, eif_trim(p + 7));
            got = 1;                                      /* the original stops here */
        } else eif_keep(c->keep_rt, p);
    }
}

/* ParseNameResFile: three nameserver lines and the domain */
void eif_parse_nameres(EifCfg *c, const u8 *b, u32 len)
{
    char line[512], *p;
    u32 pos = 0;
    int n = 0;
    c->dns[0][0] = c->dns[1][0] = c->dns[2][0] = c->domain[0] = 0;
    c->keep_ns[0] = 0;
    while (eif_line(b, len, &pos, line, sizeof line)) {
        p = eif_trim(line);
        if (!*p || *p == '#') continue;
        if (eif_ineq(p, "nameserver", 10) && (p[10] == ' ' || p[10] == '\t') && n < 3)
            eif_cpy(c->dns[n++], eif_trim(p + 10));
        else if (eif_ineq(p, "domain", 6) && (p[6] == ' ' || p[6] == '\t'))
            eif_cpy(c->domain, eif_trim(p + 6));
        else eif_keep(c->keep_ns, p);
    }
}

typedef struct { char *b; u32 len, max; } EifOut;

static void eo_put(EifOut *o, const char *fmt, ...)
{
    va_list ap;
    int n;
    if (!o->b) return;
    va_start(ap, fmt);
    n = vsnprintf(o->b + o->len, o->max - o->len, fmt, ap);
    va_end(ap);
    if (n < 0 || o->len + (u32)n >= o->max) { free(o->b); o->b = NULL; return; }
    o->len += (u32)n;
}

static u8 *eo_done(EifOut *o, u32 *len)
{
    *len = o->b ? o->len : 0;
    return (u8 *)o->b;
}

static void eo_kept(EifOut *o, const char *keep)
{
    if (keep[0]) eo_put(o, "\n# Other settings\n%s", keep);
}

/* WriteConfigFile; NULL = out of memory */
u8 *eif_build_if(const EifCfg *c, const char *ifname, u32 *len)
{
    EifOut o;
    o.max = 4096 + EIF_KEEP;
    o.len = 0;
    o.b = malloc(o.max);
    eo_put(&o, "# Configuration for interface: %s\n# Edited by " EIF_VER "\n\n", ifname);
    eo_put(&o, "# The device name is mandatory\ndevice=%s\n\n", c->device);
    if (c->unit != 0) eo_put(&o, "unit=%ld\n", c->unit);
    else eo_put(&o, "#unit=0\n");
    eo_put(&o, "\n# IP address configuration\n");
    if (c->address[0]) eo_put(&o, "%saddress=%s\n", c->configure == EIF_DHCP ? "#" : "", c->address);
    else eo_put(&o, "#address=\n");
    if (c->netmask[0]) eo_put(&o, "%snetmask=%s\n", c->configure == EIF_DHCP ? "#" : "", c->netmask);
    else eo_put(&o, "#netmask=\n");
    eo_put(&o, "\n");
    eo_put(&o, "%s\n\n", c->configure == EIF_DHCP ? "configure=dhcp" : c->configure == EIF_AUTO ? "configure=auto"
                         : c->configure == EIF_FASTAUTO ? "configure=fastauto" : "#configure=dhcp");
    eo_put(&o, "%s\n\n", c->debug ? "debug=yes" : "#debug=yes");
    eo_put(&o, "# Network buffer configuration\n");
    if (c->ipreq != 32) eo_put(&o, "iprequests=%ld\n", c->ipreq);
    else eo_put(&o, "#iprequests=32\n");
    if (c->wreq != 32) eo_put(&o, "writerequests=%ld\n", c->wreq);
    else eo_put(&o, "#writerequests=32\n");
    eo_put(&o, "\n# Traffic capture filter\n%s\n\n", c->filter == EIF_FLT_LOCAL ? "filter=local"
                         : c->filter == EIF_FLT_IPANDARP ? "filter=ipandarp"
                         : c->filter == EIF_FLT_EVERYTHING ? "filter=everything" : "#filter=local");
    eo_put(&o, "requiresinitdelay=%s\n", c->initdelay ? "yes" : "no");
    eo_kept(&o, c->keep_if);
    return eo_done(&o, len);
}

/* WriteRoutesFile */
u8 *eif_build_routes(const EifCfg *c, u32 *len)
{
    EifOut o;
    o.max = 1024 + EIF_KEEP;
    o.len = 0;
    o.b = malloc(o.max);
    eo_put(&o, "# Routes configuration\n# Edited by " EIF_VER "\n\n");
    if (c->gateway[0]) eo_put(&o, "DEFAULT %s\n", c->gateway);
    else eo_put(&o, "#DEFAULT localhost\n");
    eo_kept(&o, c->keep_rt);
    return eo_done(&o, len);
}

/* WriteNameResFile */
u8 *eif_build_nameres(const EifCfg *c, u32 *len)
{
    EifOut o;
    int i;
    o.max = 2048 + EIF_KEEP;
    o.len = 0;
    o.b = malloc(o.max);
    eo_put(&o, "# Name resolution configuration\n# Edited by " EIF_VER "\n\n");
    for (i = 0; i < 3; i++)
        if (c->dns[i][0]) eo_put(&o, "nameserver %s\n", c->dns[i]);
        else eo_put(&o, "#nameserver\n");
    eo_put(&o, "\n");
    if (c->domain[0]) eo_put(&o, "domain %s\n", c->domain);
    else eo_put(&o, "#domain\n");
    eo_kept(&o, c->keep_ns);
    return eo_done(&o, len);
}

static int eif_ipv4(const char *s)                        /* IsIPv4Address: digits and three dots */
{
    int dots = 0;
    if (!s || !*s) return 0;
    for (; *s; s++) {
        if (*s == '.') dots++;
        else if (*s < '0' || *s > '9') return 0;
    }
    return dots == 3;
}

/* QueryLiveInterface, phase 1: "ShowNetStatus <ifname>": the first bare address of a "label = value" line, the
 * next one the netmask; 1 = an address found (the interface is up) */
int eif_live_if(EifCfg *c, const u8 *b, u32 len)
{
    char line[512], *eq, *val;
    u32 pos = 0;
    int got = 0;
    while (eif_line(b, len, &pos, line, sizeof line)) {
        if (!(eq = strchr(line, '='))) continue;
        val = eif_trim(eq + 1);
        if (!eif_ipv4(val)) continue;
        if (!got) {
            eif_cpy(c->address, val);
            c->live = got = 1;
        } else {
            eif_cpy(c->netmask, val);
            break;
        }
    }
    return got;
}

/* QueryLiveInterface, phase 2: "ShowNetStatus": after the line that names 'ifname', the first "=" line the gateway,
 * the second the DNS servers, separated by commas */
void eif_live_summary(EifCfg *c, const char *ifname, const u8 *b, u32 len)
{
    char line[512], q[140], *p, *eq;
    u32 pos = 0;
    int after = 0;
    snprintf(q, sizeof q, "'%s'", ifname);
    while (eif_line(b, len, &pos, line, sizeof line)) {
        p = eif_trim(line);
        if (!(eq = strchr(p, '='))) continue;
        if (after == 0) {
            if (strstr(p, q)) after = 1;
        } else if (after == 1) {
            eif_cpy(c->gateway, eif_trim(eq + 1));
            after = 2;
        } else {
            char *dns = eif_trim(eq + 1), *comma;
            int n = 0;
            while (*dns && n < 3) {
                if ((comma = strchr(dns, ',')) != NULL) *comma = 0;
                eif_cpy(c->dns[n++], eif_trim(dns));
                if (!comma) break;
                dns = comma + 1;
            }
            break;
        }
    }
}

/* ==== shared P1 EditInterface core (UniPrefs module, NetIfManager, EditInterface): end */

/* ==== shared P2 EditInterface window (UniPrefs module, NetIfManager, EditInterface): begin */

/* a command run and waited for, its input and output on NIL:: a failing command (ShowNetStatus on an interface
 * that is not up, Version, Copy) opens no output window when the program was started from Workbench; a ">file" in
 * the command still goes to that file. Its return code, -1 = not started */
static LONG run_quiet(const char *cmd)
{
    BPTR in = Open((STRPTR)"NIL:", MODE_OLDFILE), out = Open((STRPTR)"NIL:", MODE_NEWFILE);
    LONG rc = -1;
    if (in && out) rc = SystemTags((STRPTR)cmd, SYS_Input, in, SYS_Output, out, TAG_DONE);
    if (in) Close(in);
    if (out) Close(out);
    return rc;
}

/* ---- EditInterface's window ------------------------------------------------------------------------------- */

#define EIF_ROUTES  "DEVS:Internet/routes"
#define EIF_NAMERES "DEVS:Internet/name_resolution"
#define EIF_TMP     "T:EditInterface_sns.tmp"

static const char *eif_cfg_labels[] = { "Static IP", "DHCP", "Auto (ZeroConf)", "Fast Auto (Wireless)", NULL };
static const char *eif_flt_labels[] = { "Disabled", "Local", "IP and ARP", "Everything", NULL };
static const char *eif_tabs[] = { "General", "Advanced", NULL };

static EifCfg ecfg;
static char e_path[300], e_name[128], e_title[160];
static Object *ew, *e_dev, *e_unit, *e_addr, *e_mask, *e_cfg, *e_gw, *e_dns[3], *e_dom, *e_dbg, *e_ipr, *e_wr,
    *e_flt, *e_init;

/* a file into a config part; 0 = not read */
static int eif_load(const char *path, void (*parse)(EifCfg *, const u8 *, u32))
{
    u8 *b = NULL;
    u32 l = 0;
    if (!io_load(path, &b, &l)) return 0;
    parse(&ecfg, b, l);
    free(b);
    return 1;
}

/* "ShowNetStatus [ifname]" into T: and read back; NULL = it failed */
static u8 *eif_sns(const char *ifname, u32 *len)
{
    char cmd[200];
    u8 *b = NULL;
    snprintf(cmd, sizeof cmd, ifname ? "ShowNetStatus %s >" EIF_TMP : "ShowNetStatus >" EIF_TMP, ifname);
    *len = 0;
    if (run_quiet(cmd) != 0 || !io_load(EIF_TMP, &b, len)) b = NULL;
    DeleteFile((STRPTR)EIF_TMP);
    return b;
}

/* QueryLiveInterface: only with DHCP */
static void eif_live(void)
{
    u8 *b;
    u32 l;
    int up;
    if (ecfg.configure != EIF_DHCP || !(b = eif_sns(e_name, &l))) return;
    up = eif_live_if(&ecfg, b, l);
    free(b);
    if (up && (b = eif_sns(NULL, &l)) != NULL) {
        eif_live_summary(&ecfg, e_name, b, l);
        free(b);
    }
}

/* UpdateNetFieldsState: with DHCP the stack sets them */
static void eif_fields(LONG mode)
{
    int i;
    set(e_addr, MUIA_Disabled, mode == EIF_DHCP);
    set(e_mask, MUIA_Disabled, mode == EIF_DHCP);
    set(e_gw, MUIA_Disabled, mode == EIF_DHCP);
    for (i = 0; i < 3; i++) set(e_dns[i], MUIA_Disabled, mode == EIF_DHCP);
    set(e_dom, MUIA_Disabled, mode == EIF_DHCP);
}

static void sets(Object *o, const char *v) { set(o, MUIA_String_Contents, (ULONG)v); }
static const char *gets_(Object *o) { char *v = NULL; get(o, MUIA_String_Contents, &v); return v ? v : ""; }
static LONG getv(Object *o, ULONG attr) { LONG v = 0; get(o, attr, &v); return v; }

static void eif_to_gui(void)                              /* ConfigToGUI */
{
    char b[32];
    int i;
    sets(e_dev, ecfg.device);
    snprintf(b, sizeof b, "%ld", ecfg.unit); sets(e_unit, b);
    sets(e_addr, ecfg.address);
    sets(e_mask, ecfg.netmask);
    set(e_cfg, MUIA_Cycle_Active, ecfg.configure);
    set(e_dbg, MUIA_Selected, ecfg.debug);
    snprintf(b, sizeof b, "%ld", ecfg.ipreq); sets(e_ipr, b);
    snprintf(b, sizeof b, "%ld", ecfg.wreq); sets(e_wr, b);
    set(e_flt, MUIA_Cycle_Active, ecfg.filter);
    set(e_init, MUIA_Selected, ecfg.initdelay);
    sets(e_gw, ecfg.gateway);
    for (i = 0; i < 3; i++) sets(e_dns[i], ecfg.dns[i]);
    sets(e_dom, ecfg.domain);
    eif_fields(ecfg.configure);
}

static void eif_from_gui(void)                            /* GUIToConfig */
{
    int i;
    eif_cpy(ecfg.device, gets_(e_dev));
    ecfg.unit = eif_atol(gets_(e_unit));
    eif_cpy(ecfg.address, gets_(e_addr));
    eif_cpy(ecfg.netmask, gets_(e_mask));
    ecfg.configure = (int)getv(e_cfg, MUIA_Cycle_Active);
    ecfg.debug = getv(e_dbg, MUIA_Selected) != 0;
    ecfg.ipreq = eif_atol(gets_(e_ipr));
    ecfg.wreq = eif_atol(gets_(e_wr));
    ecfg.filter = (int)getv(e_flt, MUIA_Cycle_Active);
    ecfg.initdelay = getv(e_init, MUIA_Selected) != 0;
    eif_cpy(ecfg.gateway, gets_(e_gw));
    for (i = 0; i < 3; i++) eif_cpy(ecfg.dns[i], gets_(e_dns[i]));
    eif_cpy(ecfg.domain, gets_(e_dom));
}

/* one file written; 1 = done (bug 3: a failed write is seen) */
static int eif_write(const char *path, u8 *b, u32 l)
{
    BPTR f;
    LONG w = -1;
    if (!b) return 0;
    if ((f = Open((STRPTR)path, MODE_NEWFILE)) != 0) {
        w = Write(f, b, (LONG)l);
        if (!Close(f)) w = -1;
    }
    free(b);
    return w == (LONG)l;
}

HOOK(eif_close_func)
{
    (void)h; (void)o; (void)args;
    if (!ew) return 0;
    set(ew, MUIA_Window_Open, FALSE);
    DoMethod(app, OM_REMMEMBER, (ULONG)ew);
    MUI_DisposeObject(ew);
    ew = NULL;
    return 0;
}
HOOKDEF(eif_close_hook, eif_close_func);

HOOK(eif_cancel_func)                    /* Cancel, the close gadget: after the notification, not inside it */
{
    (void)h; (void)o; (void)args;
    DoMethod(app, MUIM_Application_PushMethod, (ULONG)app, 2, MUIM_CallHook, (ULONG)&eif_close_hook);
    return 0;
}
HOOKDEF(eif_cancel_hook, eif_cancel_func);

HOOK(eif_mode_func)
{
    (void)h; (void)o;
    eif_fields((LONG)args[0]);
    return 0;
}
HOOKDEF(eif_mode_hook, eif_mode_func);

HOOK(eif_save_func)                      /* the SAVE return id of EditInterface's loop */
{
    u32 l;
    int ok;
    (void)h; (void)o; (void)args;
    eif_from_gui();
    if (!ecfg.device[0]) {
        MUI_Request(app, ew, 0, (STRPTR)"Error", (STRPTR)"*_OK", (STRPTR)"Device name is mandatory!");
        return 0;
    }
    if (ecfg.live && !MUI_Request(app, ew, 0, (STRPTR)"Warning", (STRPTR)"*_Save|_Cancel",
                                  (STRPTR)"The interface is currently active.\nChanges will only take effect after\n"
                                          "restarting the network stack."))
        return 0;
    ok = eif_write(e_path, eif_build_if(&ecfg, e_name, &l), l);
    if (ok && ecfg.configure != EIF_DHCP)                 /* with DHCP the network-wide files stay */
        ok = eif_write(EIF_ROUTES, eif_build_routes(&ecfg, &l), l)
          && eif_write(EIF_NAMERES, eif_build_nameres(&ecfg, &l), l);
    if (ok) MUI_Request(app, ew, 0, (STRPTR)"EditInterface", (STRPTR)"*_OK", (STRPTR)"Configuration saved successfully.");
    else MUI_Request(app, ew, 0, (STRPTR)"Error", (STRPTR)"*_OK", (STRPTR)"Failed to write configuration file!");
    return 0;
}
HOOKDEF(eif_save_hook, eif_save_func);

static Object *eif_str(Object **o, const char *accept, int max, const char *help)
{
    return *o = StringObject, StringFrame, MUIA_String_MaxLen, max, MUIA_CycleChain, 1,
        accept ? MUIA_String_Accept : TAG_IGNORE, (ULONG)accept, MUIA_ShortHelp, (ULONG)help, End;
}

static Object *eif_row(const char *label, Object *o)
{
    return HGroup, Child, Label2(label), Child, o, End;
}

static Object *eif_check(Object **o)
{
    *o = MUI_MakeObject(MUIO_Checkmark, NULL);
    if (*o) set(*o, MUIA_CycleChain, 1);
    return HGroup, Child, *o, Child, HSpace(0), End;
}

#define EIF_IP "0123456789."
#define EIF_NUM "0123456789"

/* EditInterface <path>: its window on that interface file; the interface's name is the file's name */
static void eif_open(const char *path)
{
    Object *save, *cancel;
    const char *name = path, *c;
    if (ew) eif_close_func(&eif_close_hook, NULL, NULL);  /* one at a time: the other one, unsaved, goes */
    for (c = path; *c; c++)
        if (*c == '/' || *c == ':') name = c + 1;
    snprintf(e_name, sizeof e_name, "%s", name);
    snprintf(e_path, sizeof e_path, "%s", path);
    eif_defaults(&ecfg);
    if (!eif_load(e_path, eif_parse_if)) {
        MUI_Request(app, win, 0, (STRPTR)"EditInterface", (STRPTR)"*_OK", (STRPTR)"Cannot read %s", (ULONG)e_path);
        return;
    }
    eif_load(EIF_ROUTES, eif_parse_routes);
    eif_load(EIF_NAMERES, eif_parse_nameres);
    eif_live();
    snprintf(e_title, sizeof e_title, "EditInterface: %s", e_name);
    ew = WindowObject, MUIA_Window_Title, (ULONG)e_title, MUIA_Window_ID, MAKE_ID('E','D','I','F'),
        MUIA_Window_RefWindow, win,
        WindowContents, VGroup,
            Child, RegisterGroup(eif_tabs), MUIA_CycleChain, 1,
                Child, VGroup,
                    Child, VGroup, GroupFrameT("Device"),
                        Child, eif_row("Device:", eif_str(&e_dev, NULL, EIF_STR, "SANA-II device driver name (e.g. v4net.device)")),
                        Child, eif_row("Unit:", eif_str(&e_unit, EIF_NUM, 8, "Device unit number (default: 0)")),
                        End,
                    Child, VGroup, GroupFrameT("IP Configuration"),
                        Child, eif_row("Configure:", e_cfg = CycleObject, MUIA_Cycle_Entries, (ULONG)eif_cfg_labels,
                            MUIA_CycleChain, 1, MUIA_ShortHelp, (ULONG)"IP address assignment method", End),
                        Child, eif_row("Address:", eif_str(&e_addr, EIF_IP, 16, "Static IPv4 address (e.g. 192.168.10.10)")),
                        Child, eif_row("Netmask:", eif_str(&e_mask, EIF_IP, 16, "Subnet mask (e.g. 255.255.255.0)")),
                        End,
                    Child, VGroup, GroupFrameT("Network"),
                        Child, eif_row("Gateway:", eif_str(&e_gw, EIF_IP, 16, "Default gateway IP address")),
                        Child, eif_row("DNS 1:", eif_str(&e_dns[0], EIF_IP, 16, "Primary DNS server")),
                        Child, eif_row("DNS 2:", eif_str(&e_dns[1], EIF_IP, 16, "Secondary DNS server")),
                        Child, eif_row("DNS 3:", eif_str(&e_dns[2], EIF_IP, 16, "Tertiary DNS server")),
                        Child, eif_row("Domain:", eif_str(&e_dom, NULL, EIF_STR, "Default domain name for lookups")),
                        End,
                    End,
                Child, VGroup,
                    Child, VGroup, GroupFrameT("Performance"),
                        Child, eif_row("IP Requests:", eif_str(&e_ipr, EIF_NUM, 8, "Number of inbound buffers (default: 32)")),
                        Child, eif_row("Write Requests:", eif_str(&e_wr, EIF_NUM, 8, "Number of outbound buffers (default: 32)")),
                        End,
                    Child, VGroup, GroupFrameT("Diagnostics"),
                        Child, eif_row("Debug:", eif_check(&e_dbg)),
                        Child, eif_row("Filter:", e_flt = CycleObject, MUIA_Cycle_Entries, (ULONG)eif_flt_labels,
                            MUIA_CycleChain, 1, MUIA_ShortHelp, (ULONG)"Traffic capture filter for monitoring", End),
                        End,
                    Child, VGroup, GroupFrameT("Compatibility"),
                        Child, eif_row("Init Delay:", eif_check(&e_init)),
                        End,
                    Child, VSpace(0),
                    End,
                End,
            Child, HGroup, MUIA_Group_SameSize, TRUE,
                Child, save = SimpleButton("_Save"),
                Child, HSpace(0),
                Child, cancel = SimpleButton("_Cancel"),
                End,
            End,
        End;
    if (!ew) return;
    DoMethod(app, OM_ADDMEMBER, (ULONG)ew);
    eif_to_gui();
    DoMethod(ew, MUIM_Notify, MUIA_Window_CloseRequest, TRUE, (ULONG)app, 2, MUIM_CallHook, (ULONG)&eif_cancel_hook);
    DoMethod(cancel, MUIM_Notify, MUIA_Pressed, FALSE, (ULONG)app, 2, MUIM_CallHook, (ULONG)&eif_cancel_hook);
    DoMethod(save, MUIM_Notify, MUIA_Pressed, FALSE, (ULONG)app, 2, MUIM_CallHook, (ULONG)&eif_save_hook);
    DoMethod(e_cfg, MUIM_Notify, MUIA_Cycle_Active, MUIV_EveryTime, (ULONG)app, 3, MUIM_CallHook, (ULONG)&eif_mode_hook,
             MUIV_TriggerValue);
    set(save, MUIA_CycleChain, 1);
    set(cancel, MUIA_CycleChain, 1);
    set(ew, MUIA_Window_Open, TRUE);
}

/* About EditInterface... (its About requester) */
HOOK(eif_about_func)
{
    (void)h; (void)o; (void)args;
    if (!MUI_Request(app, win, 0, (STRPTR)"About EditInterface", (STRPTR)"*_OK|_GitHub",
                     (STRPTR)"EditInterface " EIF_VERSION "\n\nRoadshow network interface editor\n\nAuthor: Renaud Schweingruber\n"
                             "Email: renaud.schweingruber@protonmail.com\nGitHub: https://github.com/TuKo1982/EditInterface"))
        run_quiet("OpenURL https://github.com/TuKo1982/EditInterface");
    return 0;
}
HOOKDEF(eif_about_hook, eif_about_func);

/* ==== shared P2 EditInterface window (UniPrefs module, NetIfManager, EditInterface): end */

/* ---- the program: arguments, menu, loop ---------------------------------------------------------------------- */

static const char VersionTag[] = "$VER: EditInterface " EIF_VERSION " (17.12.2026) Renaud Schweingruber";

enum { MENU_ABOUT = 1, MENU_ABOUT_MUI, MENU_QUIT };

static struct NewMenu menu_data[] = {
    { NM_TITLE, (STRPTR)"Project",       0,           0, 0, 0 },
    { NM_ITEM,  (STRPTR)"About...",      (STRPTR)"?", 0, 0, (APTR)MENU_ABOUT },
    { NM_ITEM,  (STRPTR)"About MUI...",  0,           0, 0, (APTR)MENU_ABOUT_MUI },
    { NM_ITEM,  NM_BARLABEL,             0,           0, 0, 0 },
    { NM_ITEM,  (STRPTR)"Quit",          (STRPTR)"Q", 0, 0, (APTR)MENU_QUIT },
    { NM_END,   0,                       0,           0, 0, 0 }
};

int main(void)
{
    static char path[300];
    LONG arg[1] = { 0 };
    struct RDArgs *rda;
    ULONG sigs = 0;
    int rc = RETURN_OK;
    if (!(rda = ReadArgs((STRPTR)"INTERFACE/A", arg, NULL))) {
        PrintFault(IoErr(), (STRPTR)"EditInterface");
        PutStr((STRPTR)"Usage: EditInterface <interface_name>\n");
        return RETURN_FAIL;
    }
    /* with ':' or '/' a path, else a name in DEVS:NetInterfaces (as 1.2) */
    if (strchr((char *)arg[0], ':') || strchr((char *)arg[0], '/')) snprintf(path, sizeof path, "%s", (char *)arg[0]);
    else snprintf(path, sizeof path, "%s/%s", PATH_DEVS, (char *)arg[0]);
    FreeArgs(rda);
    if (!(MUIMasterBase = OpenLibrary((STRPTR)MUIMASTER_NAME, 19))) {
        PutStr((STRPTR)"Cannot open muimaster.library v19+\n");
        return RETURN_FAIL;
    }
    app = ApplicationObject,
        MUIA_Application_Title, "EditInterface",
        MUIA_Application_Version, (ULONG)VersionTag,
        MUIA_Application_Copyright, "\xA9 2026 Renaud Schweingruber",
        MUIA_Application_Author, "Renaud Schweingruber",
        MUIA_Application_Description, "Roadshow interface config editor",
        MUIA_Application_Base, "EDITINTERFACE",
        MUIA_Application_Menu, (ULONG)menu_data,
        End;
    if (!app) {
        PutStr((STRPTR)"Cannot create application.\n");
        CloseLibrary(MUIMasterBase);
        return RETURN_FAIL;
    }
    DoMethod(app, MUIM_Notify, MUIA_Application_MenuAction, MENU_ABOUT, (ULONG)app, 2, MUIM_CallHook,
             (ULONG)&eif_about_hook);
    DoMethod(app, MUIM_Notify, MUIA_Application_MenuAction, MENU_ABOUT_MUI, (ULONG)app, 2, MUIM_Application_AboutMUI, 0);
    DoMethod(app, MUIM_Notify, MUIA_Application_MenuAction, MENU_QUIT, (ULONG)app, 2, MUIM_Application_ReturnID,
             MUIV_Application_ReturnID_Quit);
    eif_open(path);                                       /* a file it cannot read: its requester, no window */
    if (!ew) rc = RETURN_ERROR;
    /* until Cancel or the close gadget take the window away, or Quit, or Ctrl-C */
    while (ew) {
        if ((LONG)DoMethod(app, MUIM_Application_NewInput, (ULONG)&sigs) == MUIV_Application_ReturnID_Quit || !ew) break;
        if (sigs && ((sigs = Wait(sigs | SIGBREAKF_CTRL_C)) & SIGBREAKF_CTRL_C)) break;
    }
    MUI_DisposeObject(app);                               /* the editor's window is a member: it goes too */
    CloseLibrary(MUIMasterBase);
    return rc;
}
