/*
 * xmbitem.c - the "Connect to FTP" item in the XMB's Network column (in LocationFree Player's place,
 * highlighted by default), and the custom icon and Settings files.
 *
 * How: ARK's systemctrl calls a start-module handler just before each module starts. When the XMB's
 * main module (vsh_module) comes by, these are re-pointed at our functions:
 *   AddVshItem     (adds one item to a column; its call site)  -> our item instead of LocationFree Player
 *   SetFocus(6, i) (the Network column's default highlight)    -> our item's position
 *   ExecuteAction  (X pressed on an item; the function itself) -> our item: open the FTP page (native.c)
 *   scePafGetText  (label key -> text; paf's function itself)  -> our item's label, the FTP page's title
 * Each hook calls what was there before, so ARK's own XMB hooks (xmbctrl) keep working: xmbctrl patches
 * vshmain after our handler and re-points the ExecuteAction call sites at its own code, so ExecuteAction
 * and GetText are hooked at their start (the first two instructions move to a trampoline). AddVshItem
 * stays a call-site hook: xmbctrl takes over whatever that call points at, so it chains either way.
 * Credit: the byte patterns that find the sites (vshmain 6.60/6.61) and the item record's layout are
 * XmbControl's, by Total_Noob, Frostegater and codestation (ARK-4, extras/modules/xmbctrl,
 * https://github.com/PSP-Archive/ARK-4, GPL-3.0). No XmbControl code is included.
 *
 * If ExecuteAction, GetText or the AddVshItem call isn't found, nothing is patched and the item isn't
 * added. What happened is kept in RAM and written to ftpd.txt by the control thread (no file I/O in the
 * hooks: they run in the XMB's threads or the module loader).
 */
#include <pspkernel.h>
#include <string.h>
#include <stdio.h>
#include <stdarg.h>
#include "xmbitem.h"
#include "native.h"

/* ------------------------------------------------------------------------ */
/* types and imports                                                        */
/* ------------------------------------------------------------------------ */

/* the parts of the kernel's module record we read (layout of firmware 6.xx) */
typedef struct {
    u8  pad0[8];
    char modname[27];               /* 0x08 */
    u8  pad1[0x48 - 0x23];
    void *stub_top;                 /* 0x48 */
    u32 stub_size;                  /* 0x4C */
    u8  pad2[0x6C - 0x50];
    u32 text_addr;                  /* 0x6C */
    u32 text_size;                  /* 0x70 */
    u32 data_size;                  /* 0x74 */
    u32 bss_size;                   /* 0x78 */
} mod_rec_t;

typedef int (*stmod_handler_t)(mod_rec_t *);
stmod_handler_t sctrlHENSetStartModuleHandler(stmod_handler_t handler);     /* SystemCtrlForUser */
int sctrlKernelSetUserLevel(int level);                                      /* SystemCtrlForUser */
void *sce_paf_private_malloc(int size);                                      /* scePaf (stub.S) */
u16 *scePafGetText(void *a0, char *name);                                    /* scePaf (stub.S) */

/* one XMB item as vshmain keeps it (80 bytes) */
typedef struct {
    int id;
    int relocate;
    int action;
    int action_arg;
    void *context;
    char *subtitle;
    int unk;
    char play_sound;
    char memstick;
    char umd_icon;
    char image[4];
    char image_shadow[4];
    char image_glow[4];
    char text[0x25];
} vsh_item_t;

/* an import library as it sits in a module's stub area */
typedef struct {
    const char *libname;
    u16 version;
    u16 attribute;
    u8  len;                        /* entry size in words */
    u8  vstubcount;
    u16 stubcount;
    u32 *nids;
    u32 *stubs;                     /* 2 words per function */
} stub_lib_t;

#define ITEM_KEY      "pspftp_xmb"
#define ITEM_LABEL    "Connect to FTP"  /* always the same: the XMB keeps the label it last read */
#define PAGE_TITLE    "FTP Connection"  /* the USB page's title while it is the FTP page */
/* Ids: vshmain's own item table has ids 0-53 (Network 32-41); an id beyond it froze the XMB in the Network
 * column (0.4.2-0.4.5). In LocationFree's place the item keeps its id; appended it takes 39 (msg_1seg,
 * Japan's TV tuner, not added on this PSP). Its action is Online Instruction Manuals' (22, goes through
 * ExecuteAction); X reaches exec_hook through our action_arg, whatever the action. */
#define ITEM_ID       39
#define ITEM_ARG      0x5046        /* our action_arg ("FP") */
#define NID_GETTEXT   0x3874A5F8

#define OP(w)         ((u32)(w) >> 26)
#define IS_JAL(w)     (OP(w) == 3)
#define IS_J(w)       (OP(w) == 2)
#define TARGET(w, at) ((((u32)(w) & 0x03FFFFFF) << 2) | ((u32)(at) & 0xF0000000))
#define JAL_TO(f)     (0x0C000000 | (((u32)(f) >> 2) & 0x03FFFFFF))
#define J_TO(f)       (0x08000000 | (((u32)(f) >> 2) & 0x03FFFFFF))

static stmod_handler_t g_prev_handler;
static int  (*g_add)(void *a0, int topitem, vsh_item_t *item);
static int  (*g_focus)(void *a0, int col, int index);
static int  (*g_exec)(int action, int arg);
static u16 *(*g_text)(void *a0, char *name);
static int  g_hooked, g_added;
static volatile int g_toggle;

/* ------------------------------------------------------------------------ */
/* RAM log, flushed by the control thread                                   */
/* ------------------------------------------------------------------------ */

static char g_log[4096];
static volatile int g_log_len, g_log_done;

static void note_v(const char *fmt, va_list ap)
{
    char tmp[120];
    int n = vsnprintf(tmp, sizeof(tmp) - 1, fmt, ap), i;
    if (n < 0) return;
    if (n > (int)sizeof(tmp) - 2) n = (int)sizeof(tmp) - 2;
    tmp[n++] = '\n';
    if (g_log_len + n > (int)sizeof(g_log)) return;
    for (i = 0; i < n; i++)
        g_log[g_log_len + i] = tmp[i];
    g_log_len += n;
}

static void note(const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    note_v(fmt, ap);
    va_end(ap);
}

void xmbitem_note(const char *fmt, ...)     /* for native.c */
{
    va_list ap;
    va_start(ap, fmt);
    note_v(fmt, ap);
    va_end(ap);
}

void xmbitem_flush(void (*line)(const char *fmt, ...))
{
    while (g_log_done < g_log_len) {
        char tmp[124];
        int n = 0;
        while (g_log_done < g_log_len && g_log[g_log_done] != '\n' && n < (int)sizeof(tmp) - 1)
            tmp[n++] = g_log[g_log_done++];
        if (g_log_done < g_log_len && g_log[g_log_done] == '\n')
            g_log_done++;
        tmp[n] = '\0';
        line("xmb: %s", tmp);
    }
}

int xmbitem_take_toggle(void)
{
    int t = g_toggle;
    g_toggle = 0;
    return t;
}

/* ------------------------------------------------------------------------ */
/* custom files                                                             */
/* ------------------------------------------------------------------------ */

/* icon.rco: topmenu_icon.rco with LocationFree's pictures (ET/FC/FL) replaced by ours (tools/ftpicon.py).
 * The Network column can only show pictures from vshmain's Network icon table (8 entries, one per item,
 * kept as indexes in an 8-slot list with no bounds check), so our item takes LocationFree's place and icon
 * names. sysconf.rco: sysconf_plugin.rco with the FTP page's title icon in the slot of the Initial Setup
 * page's (tools/titleicon.py); native.c asks for it while the USB page is ours. vshmain's paths to the
 * originals are re-pointed at the copies when they are there and look like RCOs.
 *
 * Boot marker: icon.try is created when a boot uses them and removed once the XMB got going (our label
 * asked, or 30 s after the item list was built). A boot that finds it still there follows one that never
 * got that far: both copies are renamed to *_failed.rco and left out, so a power cycle recovers. */
#define REPLACED      "msgtop_network_lftv"     /* LocationFree Player: its place goes to our item */
#define ICON_RCO      XMBFTP_DIR "/icon.rco"
#define ICON_ORIG     "flash0:/vsh/resource/topmenu_icon.rco"
#define ICON_FAILED   XMBFTP_DIR "/icon_failed.rco"
#define SYS_RCO       XMBFTP_DIR "/sysconf.rco"
#define SYS_ORIG      "flash0:/vsh/resource/sysconf_plugin.rco"
#define SYS_FAILED    XMBFTP_DIR "/sysconf_failed.rco"
#define BOOT_MARKER   XMBFTP_DIR "/icon.try"

/* the copies are written over vshmain's own path strings: they must not be longer */
typedef char icon_path_fits[sizeof(ICON_RCO) <= sizeof(ICON_ORIG) ? 1 : -1];
typedef char sys_path_fits[sizeof(SYS_RCO) <= sizeof(SYS_ORIG) ? 1 : -1];

static volatile u32 g_label_at;     /* time the label was first asked (0: not yet) */
static volatile u32 g_items_at;     /* time the first XMB item was added (0: not yet) */
static int g_icon_ok, g_sys_ok;     /* the copies are there (checked in xmbitem_install) */
static int g_sys_on;                /* vshmain's path to the Settings file re-pointed */

/* a custom resource file: there, and starts like an RCO ("\0PRF") */
static int rco_ok(const char *path, const char *what)
{
    SceUID fd = sceIoOpen(path, PSP_O_RDONLY, 0);
    u8 h[4] = { 1, 1, 1, 1 };
    int size, ok;
    if (fd < 0)
        return 0;
    size = (int)sceIoLseek(fd, 0, PSP_SEEK_END);
    sceIoLseek(fd, 0, PSP_SEEK_SET);
    sceIoRead(fd, h, 4);
    sceIoClose(fd);
    ok = size > 4096 && h[0] == 0 && h[1] == 'P' && h[2] == 'R' && h[3] == 'F';
    note("%s: %d bytes, %s", what, size, ok ? "used" : "not an RCO: ignored");
    return ok;
}

static void check_custom_files(void)
{
    SceUID fd;
    g_icon_ok = rco_ok(ICON_RCO, "icon.rco");
    g_sys_ok = rco_ok(SYS_RCO, "sysconf.rco");
    if (!g_icon_ok && !g_sys_ok)
        return;
    fd = sceIoOpen(BOOT_MARKER, PSP_O_RDONLY, 0);
    if (fd >= 0) {                                       /* the last boot with them never got going */
        int r1 = 0, r2 = 0;
        sceIoClose(fd);
        if (g_icon_ok) {
            sceIoRemove(ICON_FAILED);
            r1 = sceIoRename(ICON_RCO, ICON_FAILED);
        }
        if (g_sys_ok) {
            sceIoRemove(SYS_FAILED);
            r2 = sceIoRename(SYS_RCO, SYS_FAILED);
        }
        sceIoRemove(BOOT_MARKER);
        g_icon_ok = g_sys_ok = 0;
        note("custom files: the last boot with them did not reach the XMB: renamed to *_failed.rco "
             "(%08X %08X), not used", (unsigned)r1, (unsigned)r2);
        return;
    }
    fd = sceIoOpen(BOOT_MARKER, PSP_O_WRONLY | PSP_O_CREAT | PSP_O_TRUNC, 0777);
    if (fd >= 0) {
        sceIoWrite(fd, "trying icon.rco\n", 16);
        sceIoClose(fd);
    }
    note("custom files: boot marker %s", fd >= 0 ? "set" : "could not be set");
}

/* called often from the control thread: removes the boot marker once the XMB got going with the copies */
void xmbitem_settle(void)
{
    static int done;
    u32 now;
    if (done || !(g_icon_ok || g_sys_ok))
        return;
    now = sceKernelGetSystemTimeLow();
    if ((g_label_at && now - g_label_at > 3000000u) || (g_items_at && now - g_items_at > 30000000u)) {
        done = 1;
        sceIoRemove(BOOT_MARKER);
        note("custom files worked (%s): boot marker removed", g_label_at ? "label drawn" : "items built");
    }
}

int xmbitem_sysconf_rco(void)
{
    return g_sys_on > 0;
}

/* Once each: a flash0 file to ms0, so the custom pictures can be made on the PC from this PSP's own copy
 * (tools/ftpicon.py, tools/titleicon.py). Skipped if the copy is already there. */
static void copy_once(const char *src, const char *dst)
{
    static u8 buf[8192];
    SceIoStat st;
    SceUID in, out;
    int n, total = 0, level;
    if (sceIoGetstat(dst, &st) >= 0)
        return;
    level = sctrlKernelSetUserLevel(8);                      /* flash0 is refused to user level otherwise */
    in = sceIoOpen(src, PSP_O_RDONLY, 0);
    out = in >= 0 ? sceIoOpen(dst, PSP_O_WRONLY | PSP_O_CREAT | PSP_O_TRUNC, 0777) : -1;
    if (in >= 0 && out >= 0) {
        while ((n = sceIoRead(in, buf, sizeof(buf))) > 0) {
            if (sceIoWrite(out, buf, n) != n) { total = -1; break; }
            total += n;
        }
    }
    if (out >= 0) sceIoClose(out);
    if (in >= 0) sceIoClose(in);
    if (level >= 0) sctrlKernelSetUserLevel(level);
    note("copy: %s -> %s: %d bytes (open %08X / %08X)", src, dst, total, (unsigned)in, (unsigned)out);
}

void xmbitem_copy_icons(void)
{
    copy_once(ICON_ORIG, XMBFTP_DIR "/topmenu_icon.rco");
    copy_once(SYS_ORIG, XMBFTP_DIR "/sysconf_plugin.rco");
}

/* ------------------------------------------------------------------------ */
/* the hooks                                                                */
/* ------------------------------------------------------------------------ */

/* The Network column's items on a PSP-3001, 6.61 (models and regions show a subset). vshmain finds some
 * of them by position (Remote Play's place, the default highlight), so the column keeps its 8 items: ours
 * goes in LocationFree Player's place, or at the end if that item isn't there and there is room. */
static const char *const g_network_items[] = {
    "msg_onlinemanual", REPLACED, "msg_skype", "msg_ps3_connection", "msg_internetradio",
    "msgtop_network_rss", "msgtop_network_browser", "msg_internet_search",
};

static int is_network(const char *text)
{
    unsigned i;
    for (i = 0; i < sizeof(g_network_items) / sizeof(g_network_items[0]); i++)
        if (strcmp(text, g_network_items[i]) == 0)
            return 1;
    return 0;
}

static int g_net_col = -1;          /* the Network column's number, once one of its items came by */
static vsh_item_t g_net_first;      /* the Network column's first item: whose action ours takes */
static int g_have_net_first;
static int g_net_pos = -1;          /* our item's position in it */
static int g_net_count;             /* Network items seen (ours not counted) */

/* adds our item to column col, built from like: in LocationFree Player's place when like is that item
 * (its id and icon names kept), else appended (same sort key as the column's items) with ITEM_ID */
static int add_ours(void *a0, int col, const vsh_item_t *like)
{
    vsh_item_t *mine = NULL;
    int replacing = strcmp(like->text, REPLACED) == 0;
    g_added = 1;
    if (IS_J(*(u32 *)sce_paf_private_malloc))              /* scePaf import linked: vshmain owns the item */
        mine = sce_paf_private_malloc(sizeof(vsh_item_t));
    if (!mine) {
        note("no memory for the item");
        return -1;
    }
    memcpy(mine, like, sizeof(vsh_item_t));
    if (!replacing)
        mine->id = ITEM_ID;
    if (g_have_net_first)
        mine->action = g_net_first.action;
    mine->relocate = 1;                                      /* as before AddVshItem stamps it */
    mine->action_arg = ITEM_ARG;                             /* what exec_hook looks for */
    mine->context = NULL;                                    /* no triangle menu */
    mine->subtitle = NULL;
    mine->play_sound = 1;
    memset(mine->text, 0, sizeof(mine->text));
    strcpy(mine->text, ITEM_KEY);
    g_net_pos = g_add(a0, col, mine);
    note("added \"" ITEM_LABEL "\" to column %d %s (id %d, action %d): position %d", col,
         replacing ? "in " REPLACED "'s place" : "at the end", mine->id, mine->action, g_net_pos);
    return g_net_pos;
}

static int add_hook(void *a0, int topitem, vsh_item_t *item)
{
    if (!g_items_at)
        g_items_at = sceKernelGetSystemTimeLow() | 1;
    if (g_added)
        return g_add(a0, topitem, item);
    if (is_network(item->text)) {
        g_net_col = topitem;
        if (!g_have_net_first) {
            memcpy(&g_net_first, item, sizeof(g_net_first));
            g_have_net_first = 1;
        }
        if (strcmp(item->text, REPLACED) == 0)
            return add_ours(a0, topitem, item);                 /* ours in its place; it is left out */
        g_net_count++;
    } else if (g_net_col >= 0 && topitem != g_net_col) {
        /* the XMB has moved on from the Network column without LocationFree Player: append ours only if
         * that keeps the column within its 8 icon slots */
        if (g_net_count < 8) {
            add_ours(a0, g_net_col, &g_net_first);
        } else {
            g_added = 1;
            note("no " REPLACED " and %d Network items: no room, item not added", g_net_count);
        }
    }
    return g_add(a0, topitem, item);
}

/* SetFocus(column, index) for the Network column's default highlight: our item's position instead */
static int focus_hook(void *a0, int col, int index)
{
    if (col == g_net_col && g_net_pos >= 0) {
        note("default highlight of column %d: %d -> %d (ours)", col, index, g_net_pos);
        index = g_net_pos;
    }
    return g_focus(a0, col, index);
}

static int exec_hook(int action, int arg)
{
    int r;
    if (arg != ITEM_ARG)
        return g_exec(action, arg);
    if (!native_usable()) {                             /* no USB page: the control thread toggles */
        g_toggle = XMBITEM_TOGGLE;
        note("X on the item: toggle");
        return 0;
    }
    native_begin();                                     /* the XMB's own USB page, as our FTP page */
    g_toggle = XMBITEM_PAGE;
    r = g_exec(2, 5);                                   /* Settings > USB Connection */
    note("X on the item: ExecuteAction(2, 5) returned %08X", (unsigned)r);
    return r;
}

static u16 g_label_w[sizeof(ITEM_LABEL)];
static u16 g_title_w[sizeof(PAGE_TITLE)];

static void widen(u16 *out, const char *s)
{
    while ((*out++ = (u8)*s++)) {}
}

static u16 *text_hook(void *a0, char *name)
{
    if (name) {
        if (strcmp(name, ITEM_KEY) == 0) {
            if (!g_label_at)
                g_label_at = sceKernelGetSystemTimeLow() | 1;
            return g_label_w;
        }
        if (native_active() && strcmp(name, "msgtop_sysconf_usb") == 0)
            return g_title_w;
    }
    return g_text(a0, name);
}

/* ------------------------------------------------------------------------ */
/* finding and patching the sites in vshmain                                */
/* ------------------------------------------------------------------------ */

static u32 find_gettext_stub(mod_rec_t *mod)
{
    u32 p = (u32)mod->stub_top, end = p + mod->stub_size;
    while (p + sizeof(stub_lib_t) <= end) {
        stub_lib_t *lib = (stub_lib_t *)p;
        int i;
        if (lib->len < 5) break;
        if (lib->libname && strcmp(lib->libname, "scePaf") == 0)
            for (i = 0; i < lib->stubcount; i++)
                if (lib->nids[i] == NID_GETTEXT)
                    return (u32)&lib->stubs[i * 2];
        p += lib->len * 4;
    }
    return 0;
}

/* An instruction that can run from somewhere else: no branch or jump (they're relative to where they
 * sit, or have a delay slot). */
static int movable(u32 w)
{
    u32 op = w >> 26, rs = (w >> 21) & 31, funct = w & 63;
    if (op == 0) return funct != 8 && funct != 9;            /* jr, jalr */
    if (op == 1 || (op >= 2 && op <= 7) || (op >= 20 && op <= 23)) return 0;
    if (op >= 16 && op <= 18 && rs == 8) return 0;           /* coprocessor branches */
    return 1;
}

/* Entry hook: fn's first two instructions go to tramp (then a jump back to fn+8), fn starts with a
 * jump to hook. Returns what the hook calls to run the original, or 0 if fn can't be hooked. If fn
 * already starts with "j x; nop" (someone else's entry hook), the hook calls x instead. */
static void *entry_hook(u32 fn, void *hook, u32 *tramp, const char *what)
{
    u32 *f = (u32 *)fn, w0 = f[0], w1 = f[1];
    void *orig;
    if (IS_J(w0) && w1 == 0) {
        orig = (void *)TARGET(w0, fn);
    } else if (movable(w0) && movable(w1)) {
        tramp[0] = w0;
        tramp[1] = w1;
        tramp[2] = J_TO(fn + 8);
        tramp[3] = 0;
        orig = tramp;
    } else {
        note("%s at %08X starts with %08X %08X: can't hook", what, (unsigned)fn, (unsigned)w0, (unsigned)w1);
        return 0;
    }
    f[0] = J_TO(hook);
    f[1] = 0;
    return orig;
}

/* every 4-byte-aligned copy of from in [a, end) becomes to (from's length, zero-padded); how many */
static int replace_string(u32 a, u32 end, const char *from, int from_size, const char *to, int to_size)
{
    int n = 0;
    for (; a + from_size <= end; a += 4)
        if (memcmp((void *)a, from, from_size) == 0) {
            memset((void *)a, 0, from_size);
            memcpy((void *)a, to, to_size);
            n++;
        }
    return n;
}

static u32 g_tramp_exec[4] __attribute__((aligned(16)));
static u32 g_tramp_text[4] __attribute__((aligned(16)));

static void patch_vshmain(mod_rec_t *mod)
{
    u32 a, end = mod->text_addr + mod->text_size, all_end = end + mod->data_size;
    u32 add_site = 0, add_target = 0, focus_site = 0, exec_fn = 0, text_fn = 0, stub;
    int add_found = 0, exec_found = 0, focus_found = 0;

    if (g_icon_ok)
        note("icon file path re-pointed: %d place(s)",
             replace_string(mod->text_addr, all_end, ICON_ORIG, sizeof(ICON_ORIG), ICON_RCO, sizeof(ICON_RCO)));
    if (g_sys_ok) {
        g_sys_on = replace_string(mod->text_addr, all_end, SYS_ORIG, sizeof(SYS_ORIG), SYS_RCO, sizeof(SYS_RCO));
        note("Settings file path re-pointed: %d place(s)", g_sys_on);
    }
    /* Network icons at boot (0.6.4): vshmain builds the pictures of the 5 Network items around the one whose
     * icon is "EU" (Internet Browser, its stock default highlight; the string sits after Settings' "BV" and
     * is used only there). Ours, the default highlight now, has LocationFree's "ET". */
    {
        static const char pat[8] = { 'B', 'V', 0, 0, 'E', 'U', 0, 0 };
        u32 found = 0;
        int count = 0;
        for (a = mod->text_addr; a + 8 <= all_end; a += 4)
            if (memcmp((void *)a, pat, 8) == 0) {
                found = a;
                count++;
            }
        if (count == 1)
            *(char *)(found + 5) = 'T';
        note("Network icons at boot: centred on %s", count == 1 ? "ET (ours)" : "EU (pattern not unique)");
    }

    for (a = mod->text_addr; a + 4 <= end; a += 4) {
        u32 w = *(u32 *)a;
        if (w == 0x00063100 && a + 16 <= end) {                  /* AddVshItem's call, 12 bytes on */
            u32 c = *(u32 *)(a + 12);
            if (IS_JAL(c) && (!add_found || TARGET(c, a + 12) == add_target)) {
                add_site = a + 12;
                add_target = TARGET(c, a + 12);
                add_found++;
            }
        } else if (w == 0x8FA6005C && a + 12 <= end && IS_JAL(*(u32 *)(a + 4)) && *(u32 *)(a + 8) == 0x24050006) {
            /* lw a2,92(sp); jal SetFocus; li a1,6: the Network column's default highlight (6.61) */
            if (!focus_found++) focus_site = a + 4;
        } else if (w == 0x3A14000F && a >= mod->text_addr + 72) {
            if (!exec_found++) exec_fn = a - 72;                 /* the pattern sits 72 bytes into it */
        }
    }
    /* paf's GetText: where our own scePaf import points (linked before vshmain starts), else where
     * vshmain's import points */
    stub = find_gettext_stub(mod);
    if (IS_J(*(u32 *)scePafGetText))
        text_fn = TARGET(*(u32 *)scePafGetText, (u32)scePafGetText);
    else if (stub && IS_J(*(u32 *)stub))
        text_fn = TARGET(*(u32 *)stub, stub);
    note("vshmain: AddVshItem calls %d, ExecuteAction %08X (%d found), GetText %08X, default highlight calls %d",
         add_found, (unsigned)exec_fn, exec_found, (unsigned)text_fn, focus_found);
    if (add_found != 1 || exec_found != 1 || !text_fn || !movable(*(u32 *)exec_fn)) {
        note("not as expected: no XMB item");
        goto out;
    }

    g_exec = entry_hook(exec_fn, exec_hook, g_tramp_exec, "ExecuteAction");
    if (!g_exec) {
        note("no XMB item");
        goto out;
    }
    g_text = entry_hook(text_fn, text_hook, g_tramp_text, "GetText");
    if (!g_text) {
        note("no XMB item");      /* the exec hook stays: it only passes calls on */
        goto out;
    }
    g_add = (void *)add_target;
    *(u32 *)add_site = JAL_TO(add_hook);
    if (focus_found == 1) {
        g_focus = (void *)TARGET(*(u32 *)focus_site, focus_site);
        *(u32 *)focus_site = JAL_TO(focus_hook);
    }
    g_hooked = 1;
    note("hooked");
out:
    sceKernelDcacheWritebackAll();
    sceKernelIcacheInvalidateAll();
}

static int on_module_start(mod_rec_t *mod)
{
    int r = g_prev_handler ? g_prev_handler(mod) : 0;   /* ARK's hooks go in first */
    if (!g_hooked && strcmp(mod->modname, "vsh_module") == 0)
        patch_vshmain(mod);
    native_patch_module(mod);                           /* the USB page as the FTP page */
    return r;
}

void xmbitem_install(void)
{
    widen(g_label_w, ITEM_LABEL);
    widen(g_title_w, PAGE_TITLE);
    check_custom_files();
    g_prev_handler = sctrlHENSetStartModuleHandler(on_module_start);
    note("start-module handler set (previous %08X)", (unsigned)g_prev_handler);
}
