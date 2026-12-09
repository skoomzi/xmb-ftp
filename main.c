/*
 * pspftpd - PSP FTP as an XMB plugin: an FTP server that runs on the XMB.
 *
 * "Connect to FTP" in the XMB's Network column (xmbitem.c) opens the XMB's own USB Connection page with
 * FTP text instead of USB (native.c) and starts the server; O on that page stops it, and the page closes
 * once the server is fully off. If the USB page can't be used, X on the item turns the server on or off
 * in the background instead. (The L+R+SQUARE combo of 0.3.0-0.7.0 was removed in 0.7.1.)
 * On: it connects with the first saved network setting that works (or uses the XMB's connection if one
 * is already up). Off: it closes everything, disconnects and frees its memory.
 * Same server as the PSP FTP app (../ftp_core.c): anonymous, passive mode, ms0:/ is the root.
 *
 * Steps go to ms0:/SEPLUGINS/xmb-ftp/ftpd.txt (rewritten at each XMB start; the previous one is kept as
 * ftpd_prev.txt) so a hang can be traced.
 *
 * Loaded by ARK from SEPLUGINS/PLUGINS.TXT:  xmb, ms0:/SEPLUGINS/pspftpd.prx, on
 * If it ever stops the XMB from starting: hold START while powering on (ARK skips plugins), then set the
 * line to off.
 *
 * User-mode module without libc (vsh/mini.c supplies the few functions needed).
 */
#include <pspkernel.h>
#include <pspctrl.h>
#include <psppower.h>
#include <psputility.h>
#include <psputility_netmodules.h>
#include <psputility_netparam.h>
#include <pspnet.h>
#include <pspnet_inet.h>
#include <pspnet_apctl.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <string.h>
#include <stdio.h>
#include <stdarg.h>
#include "ftp_core.h"
#include "xmbitem.h"
#include "native.h"

PSP_MODULE_INFO("pspftpd", PSP_MODULE_USER, 0, 1);

#define VERSION      "1.0.0"
#define STEPLOG_DIR  XMBFTP_DIR
#define STEPLOG      STEPLOG_DIR "/ftpd.txt"
#define STEPLOG_PREV STEPLOG_DIR "/ftpd_prev.txt"   /* the previous XMB start's log (kept after a hang) */
#define XFER_SIZE    (32 * 1024)
#define ACTIVITY_LEN 78
#define MODULE_ALREADY_LOADED  ((int)0x80111102)

enum { ST_OFF, ST_STARTING, ST_ON, ST_STOPPING };

static volatile int g_state = ST_OFF;
static volatile int g_serve;             /* ftp_core sessions run while this is 1 */
static volatile int g_quit;              /* module_stop: all threads end */
static volatile int g_client;            /* a client is being served */
static volatile int g_show_status;       /* FTP page: TRIANGLE shows the status */
static const char *volatile g_err;       /* why the last run stopped on its own, for the FTP page */
static char g_who[24];                   /* the client's address */
static char g_activity[ACTIVITY_LEN + 1];   /* the server's last action (ftp_core's log) */
static char g_ip[16];
static SceUID g_server_th = -1;

/* ------------------------------------------------------------------------ */
/* step log                                                                 */
/* ------------------------------------------------------------------------ */

static int g_log_started;

static void step(const char *fmt, ...)
{
    char tmp[160];
    int n;
    SceUID fd;
    va_list ap;
    va_start(ap, fmt);
    n = vsnprintf(tmp, sizeof(tmp) - 2, fmt, ap);
    va_end(ap);
    if (n < 0) n = 0;
    if (n > (int)sizeof(tmp) - 3) n = (int)sizeof(tmp) - 3;
    tmp[n++] = '\r';
    tmp[n++] = '\n';
    if (!g_log_started) {
        sceIoMkdir(STEPLOG_DIR, 0777);
        sceIoRemove(STEPLOG_PREV);
        sceIoRename(STEPLOG, STEPLOG_PREV);
    }
    fd = sceIoOpen(STEPLOG, PSP_O_WRONLY | PSP_O_CREAT | (g_log_started ? PSP_O_APPEND : PSP_O_TRUNC), 0777);
    if (fd >= 0) {
        sceIoWrite(fd, tmp, n);
        sceIoClose(fd);
        g_log_started = 1;
    }
}

/* ftp_core's log callback: the line the FTP page's status view shows */
static void activity(const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(g_activity, sizeof(g_activity), fmt, ap);
    va_end(ap);
}

/* ------------------------------------------------------------------------ */
/* network: start what isn't running yet, and later stop only what we started */
/* ------------------------------------------------------------------------ */

static int g_loaded_common, g_loaded_inet, g_did_net, g_did_inet, g_did_apctl, g_did_connect;

/* 1: loaded as a net module, 2: as a utility module, 0: was there already, < 0: both refused */
static int load_module(int net_id, int util_id, const char *name)
{
    int r = sceUtilityLoadNetModule(net_id), r2;
    step("load %s (LoadNetModule): %08X", name, r);
    if (r >= 0)
        return 1;
    if (r == MODULE_ALREADY_LOADED)
        return 0;
    r2 = sceUtilityLoadModule(util_id);
    step("load %s (LoadModule): %08X", name, r2);
    if (r2 >= 0) return 2;
    if (r2 == MODULE_ALREADY_LOADED) return 0;
    return r;   /* both refused: the calls below show whether it matters */
}

static void unload_module(int how, int net_id, int util_id, const char *name)
{
    if (how == 1) step("unload %s: %08X", name, sceUtilityUnloadNetModule(net_id));
    if (how == 2) step("unload %s: %08X", name, sceUtilityUnloadModule(util_id));
}

/* "a.b.c.d" -> 4 numbers */
static int parse_ip(const char *s, int ip4[4])
{
    int part = 0, v = -1;
    for (;; s++) {
        if (*s >= '0' && *s <= '9') {
            v = (v < 0 ? 0 : v * 10) + (*s - '0');
            if (v > 255) return -1;
        } else if (*s == '.' || *s == '\0') {
            if (v < 0 || part > 3) return -1;
            ip4[part++] = v;
            v = -1;
            if (*s == '\0') break;
        } else {
            return -1;
        }
    }
    return part == 4 ? 0 : -1;
}

static int got_ip(void)
{
    int state = -1;
    return sceNetApctlGetState(&state) == 0 && state == PSP_NET_APCTL_STATE_GOT_IP;
}

/* joins the first saved network setting that works; 0 once connected */
static int join_saved_network(void)
{
    int conf, r, state = -1;
    for (conf = 1; conf <= 10 && g_state == ST_STARTING && !g_quit; conf++) {
        netData name;
        u32 t0;
        int last = -1;
        if (sceUtilityCheckNetParam(conf) != 0)
            continue;
        memset(&name, 0, sizeof(name));
        sceUtilityGetNetParam(conf, PSP_NETPARAM_NAME, &name);
        name.asString[31] = '\0';
        r = sceNetApctlConnect(conf);
        step("connect with setting %d (%s): %08X", conf, name.asString, r);
        if (r < 0)
            continue;
        g_did_connect = 1;
        t0 = sceKernelGetSystemTimeLow();
        for (;;) {
            state = -1;
            if (sceNetApctlGetState(&state) < 0) break;
            if (state == PSP_NET_APCTL_STATE_GOT_IP) break;
            if (state == PSP_NET_APCTL_STATE_DISCONNECTED && last > PSP_NET_APCTL_STATE_DISCONNECTED) break;
            if (sceKernelGetSystemTimeLow() - t0 > 20000000u || g_state != ST_STARTING || g_quit) break;
            last = state;
            sceKernelDelayThread(100000);
        }
        step("  state %d", state);
        if (state == PSP_NET_APCTL_STATE_GOT_IP)
            return 0;
        sceNetApctlDisconnect();
        sceKernelDelayThread(500000);
    }
    return -1;
}

static int net_start(int ip4[4])
{
    int r;
    g_loaded_common = load_module(PSP_NET_MODULE_COMMON, PSP_MODULE_NET_COMMON, "COMMON");
    g_loaded_inet = load_module(PSP_NET_MODULE_INET, PSP_MODULE_NET_INET, "INET");

    r = sceNetInit(128 * 1024, 42, 4 * 1024, 42, 4 * 1024);
    step("sceNetInit: %08X", r);
    g_did_net = r >= 0;
    r = sceNetInetInit();
    step("sceNetInetInit: %08X", r);
    g_did_inet = r >= 0;
    r = sceNetApctlInit(0x8000, 48);
    step("sceNetApctlInit: %08X", r);
    g_did_apctl = r >= 0;

    if (got_ip())
        step("already connected (the XMB's connection): using it");
    else
        join_saved_network();
    if (!got_ip())
        return -1;
    {
        SceNetApctlInfo info;
        memset(&info, 0, sizeof(info));
        sceNetApctlGetInfo(PSP_NET_APCTL_INFO_IP, &info);
        memcpy(g_ip, info.ip, 15);
        g_ip[15] = '\0';
    }
    step("address %s", g_ip);
    return parse_ip(g_ip, ip4);
}

static void net_stop(void)
{
    if (g_did_connect) step("disconnect: %08X", sceNetApctlDisconnect());
    if (g_did_apctl)   step("apctl term: %08X", sceNetApctlTerm());
    if (g_did_inet)    step("inet term: %08X", sceNetInetTerm());
    if (g_did_net)     step("net term: %08X", sceNetTerm());
    unload_module(g_loaded_inet, PSP_NET_MODULE_INET, PSP_MODULE_NET_INET, "INET");
    unload_module(g_loaded_common, PSP_NET_MODULE_COMMON, PSP_MODULE_NET_COMMON, "COMMON");
    g_did_connect = g_did_apctl = g_did_inet = g_did_net = g_loaded_inet = g_loaded_common = 0;
}

/* ------------------------------------------------------------------------ */
/* server thread: one run from "on" to "off"                                */
/* ------------------------------------------------------------------------ */

/* the listening socket on port 21 (non-blocking: accept polls, so "off" is quick), or < 0 */
static int listen_21(void)
{
    int ls = sceNetInetSocket(AF_INET, SOCK_STREAM, 0), one = 1;
    struct sockaddr_in a;
    if (ls < 0) {
        step("socket: %08X", ls);
        return -1;
    }
    sceNetInetSetsockopt(ls, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
    sceNetInetSetsockopt(ls, SOL_SOCKET, SO_NONBLOCK, &one, sizeof(one));
    memset(&a, 0, sizeof(a));
    a.sin_family = AF_INET;
    a.sin_port = htons(21);
    a.sin_addr.s_addr = htonl(INADDR_ANY);
    if (sceNetInetBind(ls, (struct sockaddr *)&a, sizeof(a)) < 0 || sceNetInetListen(ls, 1) < 0) {
        step("bind/listen failed");
        sceNetInetClose(ls);
        return -2;
    }
    return ls;
}

static void serve(int ls)
{
    u32 last_check = 0;
    int zero = 0;
    while (g_state == ST_ON && !g_quit) {
        struct sockaddr_in a;
        socklen_t al = sizeof(a);
        int s = sceNetInetAccept(ls, (struct sockaddr *)&a, &al);
        if (s < 0) {
            u32 now = sceKernelGetSystemTimeLow();
            if (now - last_check > 2000000u) {
                last_check = now;
                if (!got_ip()) {
                    g_err = "CONNECTION LOST";
                    step("connection lost");
                    return;
                }
            }
            sceKernelDelayThread(100000);
            continue;
        }
        {
            u32 ip = ntohl(a.sin_addr.s_addr);
            snprintf(g_who, sizeof(g_who), "%u.%u.%u.%u", (unsigned)(ip >> 24), (unsigned)((ip >> 16) & 255),
                     (unsigned)((ip >> 8) & 255), (unsigned)(ip & 255));
        }
        sceNetInetSetsockopt(s, SOL_SOCKET, SO_NONBLOCK, &zero, sizeof(zero));
        step("client %s", g_who);
        g_client = 1;
        ftp_serve_client(s, g_who);
        g_client = 0;
        step("client %s gone", g_who);
    }
}

static int server_thread(SceSize args, void *argp)
{
    SceUID blk = -1;
    int ls = -1, ip4[4];
    (void)args; (void)argp;

    step("---- on (free memory %d KB, largest block %d KB)", (int)(sceKernelTotalFreeMemSize() / 1024),
         (int)(sceKernelMaxFreeMemSize() / 1024));
    g_activity[0] = '\0';
    if (net_start(ip4) < 0) {
        g_err = "NO CONNECTION";
        step("no connection");
        goto out;
    }
    blk = sceKernelAllocPartitionMemory(2, "pspftpd_buf", PSP_SMEM_Low, XFER_SIZE + 64, NULL);
    if (blk < 0) {
        g_err = "NOT ENOUGH MEMORY";
        step("buffer alloc failed: %08X", blk);
        goto out;
    }
    ls = listen_21();
    if (ls < 0) {
        g_err = ls == -2 ? "PORT 21 IS IN USE" : "NETWORK ERROR";
        goto out;
    }
    {
        ftp_env_t env;
        memset(&env, 0, sizeof(env));
        env.banner = "PSP FTP (XMB) " VERSION;
        memcpy(env.ip4, ip4, sizeof(env.ip4));
        env.buf = (u8 *)(((u32)sceKernelGetBlockHeadAddr(blk) + 63) & ~63u);
        env.buf_size = XFER_SIZE;
        env.running = &g_serve;
        env.log = activity;
        ftp_init(&env);
    }
    g_serve = 1;
    g_state = ST_ON;
    step("ready: ftp://%s/", g_ip);
    serve(ls);

out:
    g_serve = 0;
    if (ls >= 0) sceNetInetClose(ls);
    net_stop();
    if (blk >= 0) sceKernelFreePartitionMemory(blk);
    step("---- off");
    g_state = ST_OFF;
    return 0;
}

/* reaps the previous run, then starts a new one */
static void server_on(const char *why)
{
    if (g_server_th >= 0) {
        SceUInt timeout = 3000000;
        sceKernelWaitThreadEnd(g_server_th, &timeout);
        sceKernelDeleteThread(g_server_th);
        g_server_th = -1;
    }
    step("%s: on", why);
    g_err = 0;
    g_state = ST_STARTING;
    g_server_th = sceKernelCreateThread("pspftpd_server", server_thread, 0x30, 0x4000, PSP_THREAD_ATTR_USER, NULL);
    if (g_server_th < 0 || sceKernelStartThread(g_server_th, 0, NULL) < 0) {
        step("server thread failed: %08X", g_server_th);
        g_err = "COULD NOT START";
        g_state = ST_OFF;
    }
}

static void server_off(const char *why)
{
    if (g_state != ST_ON && g_state != ST_STARTING)
        return;
    step("%s: off", why);
    g_state = ST_STOPPING;
    g_serve = 0;
    ftp_abort();
}

/* ------------------------------------------------------------------------ */
/* the FTP page's text (native.c)                                           */
/* ------------------------------------------------------------------------ */

int native_server_busy(void)
{
    return g_state != ST_OFF;
}

/* "NO CONNECTION" -> "no connection" */
static void lower(char *out, int size, const char *s)
{
    int i;
    for (i = 0; s[i] && i < size - 1; i++)
        out[i] = (s[i] >= 'A' && s[i] <= 'Z') ? (char)(s[i] + 32) : s[i];
    out[i] = '\0';
}

/* the message on the USB page while it is the FTP page (UTF-8; U+25B3 is drawn as the TRIANGLE button) */
void native_content(char *out, int size)
{
    char why[32];
    if (native_closing() || g_state == ST_STOPPING) {
        snprintf(out, size, "Stopping the FTP server...");
    } else if (g_state == ST_STARTING) {
        snprintf(out, size, "Connecting to the network...");
    } else if (g_state == ST_ON) {
        if (!g_client)
            snprintf(out, size, "Connect an FTP client to\n\nftp://%s/", g_ip);
        else if (!g_show_status)
            snprintf(out, size, "Connected\n\n△ Show Status");
        else    /* the session's first line ("connected: <client>") repeats the line above */
            snprintf(out, size, "Connected\n\nftp://%s/ from %s\n\n%s\n\n△ Hide Status", g_ip, g_who,
                     g_activity[0] && memcmp(g_activity, "connected:", 10) != 0 ? g_activity : "Waiting for commands");
    } else if (g_err) {
        lower(why, sizeof(why), g_err);
        snprintf(out, size, "The FTP server stopped: %s.\n\nPress X to try again.", why);
    } else {
        snprintf(out, size, "The FTP server is off.\n\nPress X to try again.");
    }
}

/* ------------------------------------------------------------------------ */
/* control thread: XMB item, FTP page, power ticks                         */
/* ------------------------------------------------------------------------ */

static int control_thread(SceSize args, void *argp)
{
    SceCtrlData pad;
    u32 prev = 0, last_tick = 0, native_at = 0;
    int native_wait = 0;
    (void)args; (void)argp;
    sceKernelDelayThread(3000000);          /* let the XMB finish starting */
    step("==== pspftpd " VERSION " started on the XMB (Connect to FTP item)");
    xmbitem_copy_icons();
    xmbitem_flush(step);
    native_report(step);
    while (!g_quit) {
        u32 now, pressed;
        int toggle;
        memset(&pad, 0, sizeof(pad));
        sceCtrlPeekBufferPositive(&pad, 1);
        pressed = pad.Buttons & ~prev;
        prev = pad.Buttons;

        toggle = xmbitem_take_toggle();
        if (toggle == XMBITEM_PAGE) {           /* X on the item: the XMB is opening its USB page for us */
            step("item: USB Connection page as the FTP page");
            native_wait = 1;
            g_show_status = 0;
            native_at = sceKernelGetSystemTimeLow();
        } else if (toggle == XMBITEM_TOGGLE) {  /* X on the item, no USB page: on/off in the background */
            if (g_state == ST_OFF) server_on("item"); else server_off("item");
        }

        if (native_wait) {
            if (native_started()) {
                native_wait = 0;
                step("native page: up");
                if (g_state == ST_OFF)
                    server_on("native page");
            } else if (sceKernelGetSystemTimeLow() - native_at > 8000000u || !native_usable()) {
                native_wait = 0;
                native_abandon();
                step("native page: did not come up (X on the item toggles the server from now on)");
                native_report(step);
            }
        }
        if (native_take_closed()) {             /* O: the page stays up until the server is off */
            native_wait = 0;
            step("native page: back");
            native_report(step);
            server_off("native page");
        }

        if (native_closing()) {
            /* nothing to do but let the server stop */
        } else if (native_active()) {
            if (!native_wait && (pressed & PSP_CTRL_CROSS) && g_state == ST_OFF) {
                server_on("native page: try again");
            } else if ((pressed & PSP_CTRL_TRIANGLE) && g_state == ST_ON && g_client) {
                g_show_status = !g_show_status;
                step("native page: status %s", g_show_status ? "shown" : "hidden");
            }
        }

        xmbitem_flush(step);
        xmbitem_settle();
        now = sceKernelGetSystemTimeLow();
        if (g_state != ST_OFF && now - last_tick > 1000000u) {
            scePowerTick(PSP_POWER_TICK_SUSPEND);   /* no auto-sleep while serving */
            last_tick = now;
        }
        sceKernelDelayThread(50000);
    }
    return 0;
}

int module_start(SceSize args, void *argp)
{
    SceUID th;
    (void)args; (void)argp;
    xmbitem_install();                      /* before vshmain starts: ARK loads plugins before it */
    th = sceKernelCreateThread("pspftpd_ctrl", control_thread, 0x30, 0x1000, PSP_THREAD_ATTR_USER, NULL);
    if (th >= 0) sceKernelStartThread(th, 0, NULL);
    return 0;
}

int module_stop(SceSize args, void *argp)
{
    (void)args; (void)argp;
    server_off("module stop");
    if (g_server_th >= 0) {
        SceUInt timeout = 3000000;
        sceKernelWaitThreadEnd(g_server_th, &timeout);
    }
    g_quit = 1;
    return 0;
}
