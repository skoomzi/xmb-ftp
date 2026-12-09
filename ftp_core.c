/*
 * ftp_core.c - the FTP server's protocol part, shared by the PSP FTP app (../main.c) and the XMB plugin
 * (vsh/). One client at a time, anonymous, passive mode only. See ftp_core.h.
 *
 * Plain C with a small set of library calls (snprintf/vsnprintf, memset, strcmp, strcpy, strlen), so the
 * XMB plugin can supply its own tiny versions and link without the C library.
 */
#include <pspkernel.h>
#include <pspnet_inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <string.h>
#include <stdio.h>
#include <stdarg.h>
#include "ftp_core.h"

#define DATA_PORT0   50000
#define CMD_MAX      512
#define PATH_MAX_LEN 256

static ftp_env_t g_env;
static volatile int g_ctl = -1, g_data = -1;     /* the session's sockets, for ftp_abort */

void ftp_init(const ftp_env_t *env)
{
    g_env = *env;
}


typedef struct {
    int  ctl;                       /* control connection */
    int  pasv;                      /* passive listening socket, -1 if none */
    char cwd[PATH_MAX_LEN];         /* virtual path, "/" = ms0:/ */
    char rnfr[PATH_MAX_LEN];        /* RNFR source (device path) */
    char line[CMD_MAX];
    int  line_len;
} client_t;

static client_t *volatile g_cur;

static void data_close(int s)
{
    g_data = -1;
    sceNetInetClose(s);
}

static int g_port_next;

static int send_all(int s, const void *data, int len)
{
    const u8 *p = (const u8 *)data;
    while (len > 0) {
        int n = (int)sceNetInetSend(s, p, (size_t)len, 0);
        if (n <= 0)
            return -1;
        p += n;
        len -= n;
    }
    return 0;
}

static void reply(client_t *c, const char *fmt, ...)
{
    char tmp[PATH_MAX_LEN + 64];
    int n;
    va_list ap;
    va_start(ap, fmt);
    n = vsnprintf(tmp, sizeof(tmp) - 2, fmt, ap);
    va_end(ap);
    if (n < 0) n = 0;
    if (n > (int)sizeof(tmp) - 3) n = (int)sizeof(tmp) - 3;
    tmp[n++] = '\r';
    tmp[n++] = '\n';
    send_all(c->ctl, tmp, n);
}

/* Resolve arg against cwd into a clean virtual path ("/a/b"), handling "." and "..". */
static void resolve(const client_t *c, const char *arg, char *out)
{
    char tmp[PATH_MAX_LEN * 2];
    char *parts[64];
    int np = 0, i, n;
    char *p;
    if (arg[0] == '/')
        snprintf(tmp, sizeof(tmp), "%s", arg);
    else
        snprintf(tmp, sizeof(tmp), "%s/%s", c->cwd, arg);
    p = tmp;
    while (*p && np < 64) {
        while (*p == '/') *p++ = '\0';
        if (!*p) break;
        parts[np] = p;
        while (*p && *p != '/') p++;
        if (!strcmp(parts[np], "."))
            continue;
        if (!strcmp(parts[np], "..")) {
            if (np > 0) np--;
            continue;
        }
        np++;
    }
    n = 0;
    out[n] = '\0';
    for (i = 0; i < np; i++)
        n += snprintf(out + n, (size_t)(PATH_MAX_LEN - n > 0 ? PATH_MAX_LEN - n : 0), "/%s", parts[i]);
    if (n == 0)
        snprintf(out, PATH_MAX_LEN, "/");
}

static void to_device(const char *vpath, char *dev)
{
    snprintf(dev, PATH_MAX_LEN + 8, "ms0:%s", vpath);
}

static int is_dir(const char *dev)
{
    SceUID d = sceIoDopen(dev);
    if (d < 0)
        return 0;
    sceIoDclose(d);
    return 1;
}

static void pasv_close(client_t *c)
{
    if (c->pasv >= 0) {
        sceNetInetClose(c->pasv);
        c->pasv = -1;
    }
}

static int pasv_open(client_t *c)
{
    struct sockaddr_in a;
    int i, one = 1;
    pasv_close(c);
    for (i = 0; i < 100; i++) {
        int port = DATA_PORT0 + (g_port_next++ % 1000);
        int s = sceNetInetSocket(AF_INET, SOCK_STREAM, 0);
        if (s < 0)
            return -1;
        sceNetInetSetsockopt(s, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
        memset(&a, 0, sizeof(a));
        a.sin_family = AF_INET;
        a.sin_port = htons((u16)port);
        a.sin_addr.s_addr = htonl(INADDR_ANY);
        if (sceNetInetBind(s, (struct sockaddr *)&a, sizeof(a)) == 0 && sceNetInetListen(s, 1) == 0) {
            c->pasv = s;
            return port;
        }
        sceNetInetClose(s);
    }
    return -1;
}

/* Accept the client's data connection on the passive socket (closes the listener). */
static int data_accept(client_t *c)
{
    struct sockaddr_in a;
    socklen_t al = sizeof(a);
    int s;
    if (c->pasv < 0) {
        reply(c, "425 Use PASV or EPSV first");
        return -1;
    }
    s = sceNetInetAccept(c->pasv, (struct sockaddr *)&a, &al);
    pasv_close(c);
    if (s >= 0)
        g_data = s;
    if (s < 0) {
        reply(c, "425 No data connection");
        return -1;
    }
    return s;
}

static const char *const g_months[12] = {
    "Jan", "Feb", "Mar", "Apr", "May", "Jun", "Jul", "Aug", "Sep", "Oct", "Nov", "Dec" };

static void cmd_list(client_t *c, const char *arg, int names_only)
{
    char vp[PATH_MAX_LEN], dev[PATH_MAX_LEN + 8];
    SceIoDirent e;
    SceUID d;
    int s, n = 0, count = 0;
    while (arg[0] == '-') {                     /* skip "-l", "-a" style options some clients send */
        while (*arg && *arg != ' ') arg++;
        while (*arg == ' ') arg++;
    }
    resolve(c, arg, vp);
    to_device(vp, dev);
    d = sceIoDopen(dev);
    if (d < 0) {
        pasv_close(c);
        reply(c, "550 Can't open %s", vp);
        return;
    }
    reply(c, "150 Listing %s", vp);
    s = data_accept(c);
    if (s < 0) {
        sceIoDclose(d);
        return;
    }
    memset(&e, 0, sizeof(e));
    while (sceIoDread(d, &e) > 0) {
        const char *nm = e.d_name;
        if (strcmp(nm, ".") && strcmp(nm, "..")) {
            if (n > g_env.buf_size - 400) {
                send_all(s, g_env.buf, n);
                n = 0;
            }
            if (names_only) {
                n += snprintf((char *)g_env.buf + n, (size_t)(g_env.buf_size - n), "%s\r\n", nm);
            } else {
                int dir = FIO_S_ISDIR(e.d_stat.st_mode);
                ScePspDateTime *t = &e.d_stat.sce_st_mtime;
                int mon = (t->month >= 1 && t->month <= 12) ? t->month - 1 : 0;
                n += snprintf((char *)g_env.buf + n, (size_t)(g_env.buf_size - n),
                              "%crw-rw-rw- 1 psp psp %10u %s %2d %04d %s\r\n",
                              dir ? 'd' : '-', dir ? 0u : (unsigned)e.d_stat.st_size,
                              g_months[mon], t->day, t->year, nm);
            }
            count++;
        }
        memset(&e, 0, sizeof(e));
    }
    sceIoDclose(d);
    if (n > 0)
        send_all(s, g_env.buf, n);
    data_close(s);
    reply(c, "226 %d entries", count);
}

static void cmd_retr(client_t *c, const char *arg)
{
    char vp[PATH_MAX_LEN], dev[PATH_MAX_LEN + 8];
    SceUID fd;
    int s, n, err = 0;
    u32 total = 0;
    resolve(c, arg, vp);
    to_device(vp, dev);
    fd = sceIoOpen(dev, PSP_O_RDONLY, 0);
    if (fd < 0) {
        pasv_close(c);
        reply(c, "550 Can't open %s", vp);
        return;
    }
    reply(c, "150 Sending %s", vp);
    s = data_accept(c);
    if (s < 0) {
        sceIoClose(fd);
        return;
    }
    while ((n = sceIoRead(fd, g_env.buf, g_env.buf_size)) > 0) {
        if (send_all(s, g_env.buf, n) < 0) { err = 1; break; }
        total += (u32)n;
    }
    if (n < 0) err = 1;
    sceIoClose(fd);
    data_close(s);
    if (err) {
        reply(c, "426 Transfer failed");
        g_env.log("send %s: FAILED after %u bytes", vp, (unsigned)total);
    } else {
        reply(c, "226 Sent %u bytes", (unsigned)total);
        g_env.log("send %s (%u bytes)", vp, (unsigned)total);
    }
}

static void cmd_stor(client_t *c, const char *arg)
{
    char vp[PATH_MAX_LEN], dev[PATH_MAX_LEN + 8];
    SceUID fd;
    int s, n, err = 0;
    u32 total = 0;
    resolve(c, arg, vp);
    to_device(vp, dev);
    fd = sceIoOpen(dev, PSP_O_WRONLY | PSP_O_CREAT | PSP_O_TRUNC, 0777);
    if (fd < 0) {
        pasv_close(c);
        reply(c, "550 Can't create %s", vp);
        return;
    }
    reply(c, "150 Receiving %s", vp);
    s = data_accept(c);
    if (s < 0) {
        sceIoClose(fd);
        return;
    }
    while ((n = (int)sceNetInetRecv(s, g_env.buf, g_env.buf_size, 0)) > 0) {
        if (sceIoWrite(fd, g_env.buf, n) != n) { err = 1; break; }
        total += (u32)n;
    }
    if (n < 0) err = 1;
    if (sceIoClose(fd) < 0) err = 1;
    data_close(s);
    if (err) {
        reply(c, "451 Write failed after %u bytes", (unsigned)total);
        g_env.log("receive %s: FAILED after %u bytes", vp, (unsigned)total);
    } else {
        reply(c, "226 Received %u bytes", (unsigned)total);
        g_env.log("receive %s (%u bytes)", vp, (unsigned)total);
    }
}

/* Returns 0 to keep going, 1 to close the connection */
static int dispatch(client_t *c, char *cmd)
{
    char *arg = cmd;
    char vp[PATH_MAX_LEN], dev[PATH_MAX_LEN + 8];
    int i;
    while (*arg && *arg != ' ') arg++;
    if (*arg) *arg++ = '\0';
    while (*arg == ' ') arg++;
    for (i = 0; cmd[i]; i++)
        if (cmd[i] >= 'a' && cmd[i] <= 'z') cmd[i] -= 32;

    if (!strcmp(cmd, "USER"))      reply(c, "331 Any password will do");
    else if (!strcmp(cmd, "PASS")) reply(c, "230 Logged in");
    else if (!strcmp(cmd, "SYST")) reply(c, "215 UNIX Type: L8");
    else if (!strcmp(cmd, "FEAT")) reply(c, "211-Features:\r\n SIZE\r\n EPSV\r\n PASV\r\n211 End");
    else if (!strcmp(cmd, "OPTS") || !strcmp(cmd, "TYPE") || !strcmp(cmd, "MODE") || !strcmp(cmd, "STRU") ||
             !strcmp(cmd, "NOOP"))
        reply(c, "200 OK");
    else if (!strcmp(cmd, "PWD") || !strcmp(cmd, "XPWD"))
        reply(c, "257 \"%s\"", c->cwd);
    else if (!strcmp(cmd, "CWD") || !strcmp(cmd, "XCWD") || !strcmp(cmd, "CDUP")) {
        resolve(c, !strcmp(cmd, "CDUP") ? ".." : arg, vp);
        to_device(vp, dev);
        if (is_dir(dev)) {
            snprintf(c->cwd, sizeof(c->cwd), "%s", vp);
            reply(c, "250 Now in %s", vp);
        } else {
            reply(c, "550 No such directory: %s", vp);
        }
    } else if (!strcmp(cmd, "PASV")) {
        int port = pasv_open(c);
        if (port < 0) reply(c, "425 Can't open a data port");
        else reply(c, "227 Entering Passive Mode (%d,%d,%d,%d,%d,%d)", g_env.ip4[0], g_env.ip4[1], g_env.ip4[2], g_env.ip4[3],
                   port >> 8, port & 255);
    } else if (!strcmp(cmd, "EPSV")) {
        int port = pasv_open(c);
        if (port < 0) reply(c, "425 Can't open a data port");
        else reply(c, "229 Entering Extended Passive Mode (|||%d|)", port);
    } else if (!strcmp(cmd, "PORT") || !strcmp(cmd, "EPRT")) {
        reply(c, "502 Active mode not supported, use passive");
    } else if (!strcmp(cmd, "LIST")) cmd_list(c, arg, 0);
    else if (!strcmp(cmd, "NLST")) cmd_list(c, arg, 1);
    else if (!strcmp(cmd, "RETR")) cmd_retr(c, arg);
    else if (!strcmp(cmd, "STOR")) cmd_stor(c, arg);
    else if (!strcmp(cmd, "SIZE")) {
        SceIoStat st;
        resolve(c, arg, vp);
        to_device(vp, dev);
        memset(&st, 0, sizeof(st));
        if (sceIoGetstat(dev, &st) < 0 || FIO_S_ISDIR(st.st_mode)) reply(c, "550 No such file");
        else reply(c, "213 %u", (unsigned)st.st_size);
    } else if (!strcmp(cmd, "DELE")) {
        resolve(c, arg, vp);
        to_device(vp, dev);
        if (sceIoRemove(dev) < 0) reply(c, "550 Can't delete %s", vp);
        else { reply(c, "250 Deleted"); g_env.log("delete %s", vp); }
    } else if (!strcmp(cmd, "MKD") || !strcmp(cmd, "XMKD")) {
        resolve(c, arg, vp);
        to_device(vp, dev);
        if (sceIoMkdir(dev, 0777) < 0) reply(c, "550 Can't create %s", vp);
        else { reply(c, "257 \"%s\" created", vp); g_env.log("new folder %s", vp); }
    } else if (!strcmp(cmd, "RMD") || !strcmp(cmd, "XRMD")) {
        resolve(c, arg, vp);
        to_device(vp, dev);
        if (sceIoRmdir(dev) < 0) reply(c, "550 Can't remove %s", vp);
        else { reply(c, "250 Removed"); g_env.log("remove folder %s", vp); }
    } else if (!strcmp(cmd, "RNFR")) {
        SceIoStat st;
        resolve(c, arg, vp);
        to_device(vp, c->rnfr);
        if (sceIoGetstat(c->rnfr, &st) < 0) { c->rnfr[0] = '\0'; reply(c, "550 No such file"); }
        else reply(c, "350 Ready for RNTO");
    } else if (!strcmp(cmd, "RNTO")) {
        resolve(c, arg, vp);
        to_device(vp, dev);
        if (!c->rnfr[0]) reply(c, "503 RNFR first");
        else if (sceIoRename(c->rnfr, dev) < 0) reply(c, "550 Rename failed");
        else { reply(c, "250 Renamed"); g_env.log("rename %s -> %s", c->rnfr + 4, vp); }
        c->rnfr[0] = '\0';
    } else if (!strcmp(cmd, "ABOR")) {
        pasv_close(c);
        reply(c, "226 OK");
    } else if (!strcmp(cmd, "QUIT")) {
        reply(c, "221 Bye");
        return 1;
    } else {
        reply(c, "502 %s not supported", cmd);
    }
    return 0;
}

void ftp_serve_client(int s, const char *who)
{
    static client_t c;
    memset(&c, 0, sizeof(c));
    c.ctl = s;
    c.pasv = -1;
    g_cur = &c;
    g_ctl = s;
    strcpy(c.cwd, "/");
    g_env.log("connected: %s", who);
    reply(&c, "220 %s ready", g_env.banner);
    while ((*g_env.running)) {
        char ch;
        int n = (int)sceNetInetRecv(s, &ch, 1, 0);
        if (n <= 0)
            break;
        if (ch == '\n') {
            if (c.line_len && c.line[c.line_len - 1] == '\r')
                c.line_len--;
            c.line[c.line_len] = '\0';
            c.line_len = 0;
            if (c.line[0] && dispatch(&c, c.line))
                break;
        } else if (c.line_len < CMD_MAX - 1) {
            c.line[c.line_len++] = ch;
        }
    }
    pasv_close(&c);
    g_ctl = -1;
    g_cur = NULL;
    sceNetInetClose(s);
    g_env.log("disconnected");
}

/* Called from another thread to end the current session quickly: shuts its sockets down, so blocked
 * receives and accepts return and ftp_serve_client finishes. */
void ftp_abort(void)
{
    client_t *c = g_cur;
    int s;
    if ((s = g_data) >= 0) sceNetInetShutdown(s, 2);
    if (c && (s = c->pasv) >= 0) sceNetInetShutdown(s, 2);
    if ((s = g_ctl) >= 0) sceNetInetShutdown(s, 2);
}
