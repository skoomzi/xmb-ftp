#ifndef PSPFTPD_NATIVE_H
#define PSPFTPD_NATIVE_H

/* The FTP page as the XMB's own USB Connection page (native.c) */

#define NATIVE_TEXT_MAX 240

void native_patch_module(void *mod);    /* start-module handler: sysconf_plugin_module as it loads */
int  native_usable(void);               /* 0 if that module was not the expected one */
void native_begin(void);                /* just before ExecuteAction(2, 5) for our item */
void native_abandon(void);              /* the page never came up */
int  native_active(void);               /* our page is up (also while it waits to close) */
int  native_closing(void);              /* O was pressed: the page waits for the server to be off */
int  native_started(void);              /* the page's init ran since native_begin */
int  native_take_closed(void);          /* 1 once after O closed our page */
void native_report(void (*line)(const char *fmt, ...));

void native_content(char *out, int size);   /* main.c: the page's message right now */
int  native_server_busy(void);              /* main.c: the FTP server is not fully off yet */

#endif
