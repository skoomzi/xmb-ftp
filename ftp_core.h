/*
 * ftp_core.h - FTP protocol part shared by the PSP FTP app and the XMB plugin.
 *
 * The host program owns the network and the listening socket; for each accepted control connection it
 * calls ftp_serve_client, which runs that session to the end (QUIT, disconnect, *running == 0 or
 * ftp_abort) and closes the socket. The memory stick root (ms0:/) is the FTP root.
 */
#ifndef PSPFTP_CORE_H
#define PSPFTP_CORE_H

#include <psptypes.h>

typedef struct {
    const char *banner;                 /* shown in the 220 greeting, e.g. "PSP FTP 0.3.0" */
    int ip4[4];                         /* our address, for PASV replies */
    u8 *buf;                            /* transfer buffer (64-byte aligned is best) */
    int buf_size;                       /* at least 4 KB */
    volatile int *running;              /* sessions end when this becomes 0 */
    void (*log)(const char *fmt, ...);  /* one line of activity ("receive /x (n bytes)") */
} ftp_env_t;

void ftp_init(const ftp_env_t *env);    /* copies env; call before the first session */
void ftp_serve_client(int sock, const char *who);
void ftp_abort(void);                   /* from another thread: shut the current session's sockets */

#endif
