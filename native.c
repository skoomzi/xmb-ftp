/*
 * native.c - the FTP page as the XMB's own USB Connection page (0.6.0).
 *
 * "Connect to FTP" asks the XMB to open Settings > USB Connection (ExecuteAction(2, 5)): the page comes
 * from sysconf_plugin_module, with the XMB's wave background, title bar, clock, battery and "O Back". While
 * the page is ours (g_native), these places in that module are changed when it loads (firmware 6.61):
 *
 *   its USB start (called once by the page's init): skipped, so no USB driver is started or activated and
 *     a cable never gives the stick to a PC while FTP runs. What the page needs from it is made here: its
 *     event flag and its event thread. When the page closes it waits for that thread to end (0.6.0 had
 *     none and the page hung on exit); ours ends once the FTP server is fully off (0.6.9);
 *   its USB stop (called when O closes the page): skipped (our event flag is deleted), the message becomes
 *     "Stopping the FTP server..." and the control thread is told to stop the server;
 *   its sceUsbGetState import (polled by the page's update): "no cable", so the page shows its one centred
 *     message (text_usb_connect_error), whose text is set here to the FTP status on each poll it changes;
 *   its scePaf FindWidget import: passes everything on, keeping the message's text widget;
 *   its scePaf texture import: "tex_bar_usb_icon" (the title icon) becomes "tex_bar_init_icon", which
 *     holds our arrows in sysconf.rco (only when the XMB loads that file, see xmbitem.c).
 *
 * The title ("msgtop_sysconf_usb") is swapped in xmbitem.c's GetText hook while native_active().
 * Settings > USB Connection itself keeps working: with g_native 0 every changed place just calls the
 * original. If the module is not the expected one (offsets don't hold), nothing is changed and X on the
 * item toggles the server in the background instead.
 */
#include <pspkernel.h>
#include <string.h>
#include "native.h"
#include "xmbitem.h"

/* sysconf_plugin_module of 6.61: offsets from its text start */
#define OFF_START_CALL  0xCF1C          /* jal usb_start (page init) */
#define OFF_START_FN    0xAE9C
#define OFF_STOP_CALL   0xB3D0          /* jal usb_stop (page exit) */
#define OFF_STOP_FN     0xAFF4
#define OFF_FLAG_HI     0x20            /* in usb start: lui s0,hi ... sw v0,lo(s0): the event flag id */
#define OFF_FLAG_LO     0x6C
#define OFF_THREAD_HI   0x10C           /* lui v1,hi ... sw v0,lo(v1): the event thread id */
#define OFF_THREAD_LO   0x11C
#define NID_USB_STATE   0xC21645A4      /* sceUsbGetState */
#define NID_FIND_WIDGET 0xB94AD2A4      /* scePaf: plane, name -> widget */
#define NID_TEXTURE     0x23A245C3      /* scePaf: out, plugin, texture name */
#define USB_ICON        "tex_bar_usb_icon"
#define FTP_ICON        "tex_bar_init_icon"
#define ERROR_WIDGET    "text_usb_connect_error"
#define SETTEXT_SLOT    45              /* text widget vtable: SetText(widget, wstring *, 0) */

#define REC_NAME    0x08
#define REC_STUB    0x48
#define REC_STUBSZ  0x4C
#define REC_TEXT    0x6C
#define REC_TEXTSZ  0x70

#define OP_JR_RA    0x03E00008u
#define JAL(a)      (0x0C000000u | (((u32)(a) >> 2) & 0x03FFFFFFu))
#define J(a)        (0x08000000u | (((u32)(a) >> 2) & 0x03FFFFFFu))
#define IS_J(w)     (((u32)(w) >> 26) == 2)
#define TARGET(w, at) ((((u32)(w) & 0x03FFFFFFu) << 2) | ((u32)(at) & 0xF0000000u))

void *scePafStrAlloc(int size);         /* scePaf 0x77ADEAEB (stub.S): what paf strings are allocated with */
void  scePafStrFree(void *p);           /* scePaf 0x9AF12ADC (stub.S) */

typedef struct { u16 *data; int len; int pad[2]; } paf_wstring_t;

typedef struct {
    u32 name;
    u16 version, attr;
    u8 ent_len, var_count;
    u16 func_count;
    u32 nids, stubs;
} import_t;

static volatile int g_native;           /* the open USB page is our FTP page */
static volatile int g_started;          /* its init ran (our start stand-in was called) */
static volatile int g_closed;           /* it closed (our stop stand-in was called) */
static volatile int g_closing;          /* O was pressed: the page waits for the FTP server to be off */
static int g_failed, g_loads;
static void *volatile g_msg_widget;
static int g_polls, g_sets;
static char g_shown[NATIVE_TEXT_MAX];   /* text last set on the widget */
static char g_log[200];

static volatile SceUID *g_flag_slot, *g_thread_slot;  /* sysconf's ids of its USB event flag and thread */
static SceUID g_our_flag = -1;
static int (*g_usb_start)(void);
static int (*g_usb_stop)(void);
static void *(*g_find)(void *, const char *, void *, void *);
static int (*g_texture)(void *, void *, const char *, void *);
static u32 g_state_tramp[2] __attribute__((aligned(8)));

/* ------------------------------------------------------------------------ */
/* stand-ins                                                                */
/* ------------------------------------------------------------------------ */

/* Stands in for the page's USB event thread. On exit sysconf polls (timeout 0, once per frame) for this
 * thread to end before it closes the page, so it lives until the FTP server is fully off: the page stays
 * up, showing "Stopping...", and the XMB keeps running meanwhile. At most 20 s. */
#define CLOSE_MAX_US 20000000u

static int until_ftp_off(SceSize args, void *argp)
{
    u32 t0 = 0, now;
    int why = 0;
    (void)args; (void)argp;
    for (;;) {
        sceKernelDelayThread(50000);
        if (!g_closing)
            continue;
        now = sceKernelGetSystemTimeLow();
        if (!t0)
            t0 = now;
        if (!g_closed && !native_server_busy()) {       /* the control thread took the close and the server is off */
            sceKernelDelayThread(300000);               /* its last log lines */
            break;
        }
        if (now - t0 > CLOSE_MAX_US) {
            why = 1;
            break;
        }
    }
    xmbitem_note("native: page closes after %u ms%s (polls %d)", (unsigned)((sceKernelGetSystemTimeLow() - t0) / 1000),
                 why ? ", gave up waiting for the server" : ", server off", g_polls);
    g_msg_widget = 0;
    g_native = 0;
    g_closing = 0;
    return 0;
}

static void set_text(void *w, const char *s)
{
    paf_wstring_t ws;
    u16 *buf;
    int n = (int)strlen(s), i, m = 0;
    void (*fn)(void *, paf_wstring_t *, int);
    buf = scePafStrAlloc((n + 1) * 2);
    if (!buf)
        return;
    for (i = 0; i < n; i++) {           /* UTF-8 in, UTF-16 out (up to 3-byte sequences) */
        u32 c = (u8)s[i];
        if (c >= 0xE0 && i + 2 < n) {
            c = ((c & 0x0F) << 12) | (((u8)s[i + 1] & 0x3F) << 6) | ((u8)s[i + 2] & 0x3F);
            i += 2;
        } else if (c >= 0xC0 && i + 1 < n) {
            c = ((c & 0x1F) << 6) | ((u8)s[i + 1] & 0x3F);
            i += 1;
        }
        buf[m++] = (u16)c;
    }
    buf[m] = 0;
    n = m;
    memset(&ws, 0, sizeof(ws));
    ws.data = buf;
    ws.len = n;
    fn = (void (*)(void *, paf_wstring_t *, int))(*(void ***)w)[SETTEXT_SLOT];
    fn(w, &ws, 0);
    if (ws.data == buf)                 /* copied: ours to free (if it was swapped, the widget owns it) */
        scePafStrFree(buf);
    if (!g_sets)
        xmbitem_note("native: first message set (%s)", ws.data == buf ? "copied" : "taken");
    g_sets++;
}

static int n_start(void)
{
    SceUID th;
    if (!g_native)
        return g_usb_start();
    g_our_flag = sceKernelCreateEventFlag("SceVshUsbEvent", 0, 0, 0);
    *g_flag_slot = g_our_flag;
    g_closing = 0;
    th = sceKernelCreateThread("SceVshUsbEvent", until_ftp_off, 0x21, 0x1000, 0, 0);
    if (th >= 0)
        sceKernelStartThread(th, 0, 0);
    *g_thread_slot = th;
    xmbitem_note("native: page init, USB start skipped (flag %08X, thread %08X)", (unsigned)g_our_flag,
                 (unsigned)th);
    g_started = 1;
    return 0;
}

static int n_stop(void)
{
    if (!g_native)
        return g_usb_stop();
    if (g_closing)
        return 0;
    if (g_our_flag >= 0 && *g_flag_slot == g_our_flag)
        sceKernelDeleteEventFlag(g_our_flag);
    g_our_flag = -1;
    xmbitem_note("native: page exit, USB stop skipped (polls %d, text sets %d); waiting for the server", g_polls, g_sets);
    g_closing = 1;                      /* the page stays ours (texts, title) until until_ftp_off ends */
    if (g_msg_widget) {                 /* its 100 ms timer is gone by now: set the text once ourselves */
        native_content(g_shown, sizeof(g_shown));
        set_text(g_msg_widget, g_shown);
    }
    g_closed = 1;
    return 0;
}

static void *n_find(void *plane, const char *name, void *a2, void *a3)
{
    void *w = g_find(plane, name, a2, a3);
    if (w && name && strcmp(name, ERROR_WIDGET) == 0)
        g_msg_widget = w;
    return w;
}

static int n_texture(void *out, void *plugin, const char *name, void *a3)
{
    if (g_native && name && xmbitem_sysconf_rco() && strcmp(name, USB_ICON) == 0) {
        xmbitem_note("native: title icon %s -> %s", USB_ICON, FTP_ICON);
        name = FTP_ICON;
    }
    return g_texture(out, plugin, name, a3);
}

static int n_usb_state(void)
{
    int (*real)(void) = (int (*)(void))(void *)g_state_tramp;
    if (!g_native)
        return real();
    g_polls++;
    if (g_msg_widget) {
        char now[NATIVE_TEXT_MAX];
        native_content(now, sizeof(now));
        if (strcmp(now, g_shown) != 0 || g_polls < 4) {
            set_text(g_msg_widget, now);
            strcpy(g_shown, now);
        }
    }
    return 0;                           /* no cable: the page shows its centred message */
}

/* ------------------------------------------------------------------------ */
/* patching                                                                 */
/* ------------------------------------------------------------------------ */

static int user_addr(u32 a)
{
    return a >= 0x08000000u && a < 0x0C000000u;
}

/* the stub of lib/nid in a module's import area, or 0 */
static u32 *find_stub(u32 top, u32 size, const char *lib, u32 nid)
{
    u32 p = top;
    while (p + sizeof(import_t) <= top + size) {
        const import_t *e = (const import_t *)p;
        int i;
        if (e->ent_len < 5)
            break;
        if (user_addr(e->name) && user_addr(e->nids) && user_addr(e->stubs) &&
            strcmp((const char *)e->name, lib) == 0)
            for (i = 0; i < e->func_count; i++)
                if (((const u32 *)e->nids)[i] == nid)
                    return (u32 *)(e->stubs + 8 * i);
        p += e->ent_len * 4;
    }
    return 0;
}

/* lui rt,hi at hi_at ... sw v0,lo(rt) at lo_at: the address stored to, or 0 */
static u32 stored_to(u32 hi_at, u32 lo_at)
{
    u32 hi = *(u32 *)hi_at, lo = *(u32 *)lo_at;
    if ((hi >> 26) != 0x0F || (lo >> 26) != 0x2B || ((lo >> 16) & 31) != 2 || ((lo >> 21) & 31) != ((hi >> 16) & 31))
        return 0;
    return ((hi & 0xFFFFu) << 16) + (u32)(int)(short)(lo & 0xFFFFu);
}

static void note(const char *what)
{
    int n = (int)strlen(g_log), i = 0;
    if (n && n + 2 < (int)sizeof(g_log)) g_log[n++] = ' ';
    while (what[i] && n + 1 < (int)sizeof(g_log))
        g_log[n++] = what[i++];
    g_log[n] = '\0';
}

void native_patch_module(void *mod)
{
    const char *name = (const char *)mod + REC_NAME;
    u32 text = *(u32 *)((u8 *)mod + REC_TEXT), tsize = *(u32 *)((u8 *)mod + REC_TEXTSZ);
    u32 top = *(u32 *)((u8 *)mod + REC_STUB), size = *(u32 *)((u8 *)mod + REC_STUBSZ);
    u32 *start_call, *stop_call, *st_state, *st_find, *st_tex;
    if (strcmp(name, "sysconf_plugin_module") != 0)
        return;
    g_loads++;
    g_log[0] = '\0';
    if (!user_addr(text) || tsize < OFF_START_CALL + 4 || !user_addr(top) || size > 0x10000) {
        note("module record not as expected");
        g_failed = 1;
        return;
    }
    start_call = (u32 *)(text + OFF_START_CALL);
    stop_call = (u32 *)(text + OFF_STOP_CALL);
    st_state = find_stub(top, size, "sceUsb", NID_USB_STATE);
    st_find = find_stub(top, size, "scePaf", NID_FIND_WIDGET);
    st_tex = find_stub(top, size, "scePaf", NID_TEXTURE);
    if (*start_call != JAL(text + OFF_START_FN)) note("usb start call differs");
    if (*stop_call != JAL(text + OFF_STOP_FN)) note("usb stop call differs");
    if (!st_state || st_state[0] != OP_JR_RA || (st_state[1] & 0xFC00003Fu) != 0x0000000Cu)
        note("sceUsbGetState stub differs");
    if (!st_find || !IS_J(st_find[0]) || st_find[1] != 0) note("FindWidget stub differs");
    if (!st_tex || !IS_J(st_tex[0]) || st_tex[1] != 0) note("texture stub differs");
    g_flag_slot = (SceUID *)stored_to(text + OFF_START_FN + OFF_FLAG_HI, text + OFF_START_FN + OFF_FLAG_LO);
    g_thread_slot = (SceUID *)stored_to(text + OFF_START_FN + OFF_THREAD_HI, text + OFF_START_FN + OFF_THREAD_LO);
    if (!user_addr((u32)g_flag_slot) || !user_addr((u32)g_thread_slot)) note("usb start's ids not found");
    if (g_log[0]) {
        g_failed = 1;                   /* nothing changed: the old page is used */
        return;
    }
    g_usb_start = (int (*)(void))(text + OFF_START_FN);
    g_usb_stop = (int (*)(void))(text + OFF_STOP_FN);
    g_find = (void *(*)(void *, const char *, void *, void *))TARGET(st_find[0], (u32)st_find);
    g_texture = (int (*)(void *, void *, const char *, void *))TARGET(st_tex[0], (u32)st_tex);
    g_state_tramp[0] = st_state[0];     /* jr ra; syscall n: the real call, from here */
    g_state_tramp[1] = st_state[1];
    *start_call = JAL(n_start);
    *stop_call = JAL(n_stop);
    st_find[0] = J(n_find);
    st_tex[0] = J(n_texture);
    st_state[1] = 0;                    /* nop first: a call in between just returns */
    st_state[0] = J(n_usb_state);
    sceKernelDcacheWritebackAll();
    sceKernelIcacheInvalidateAll();
    g_failed = 0;
    note("patched");
}

/* ------------------------------------------------------------------------ */
/* control                                                                  */
/* ------------------------------------------------------------------------ */

int native_usable(void)
{
    return !g_failed;                   /* not loaded yet counts as usable: it is patched as it loads */
}

void native_begin(void)
{
    g_closed = 0;
    g_closing = 0;
    g_started = 0;
    g_msg_widget = 0;
    g_polls = 0;
    g_shown[0] = '\0';
    g_native = 1;
}

void native_abandon(void)
{
    g_native = 0;
    g_msg_widget = 0;
}

int native_active(void)
{
    return g_native;
}

int native_closing(void)
{
    return g_native && g_closing;
}

int native_started(void)
{
    return g_started;
}

int native_take_closed(void)
{
    if (!g_closed)
        return 0;
    g_closed = 0;
    return 1;
}

void native_report(void (*line)(const char *fmt, ...))
{
    line("native: sysconf loads %d, %s; page polls %d, text sets %d, message widget %s", g_loads,
         g_log[0] ? g_log : "not loaded yet", g_polls, g_sets, g_msg_widget ? "found" : "not found");
}
