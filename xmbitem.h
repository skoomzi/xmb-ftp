#ifndef PSPFTPD_XMBITEM_H
#define PSPFTPD_XMBITEM_H

/* "Connect to FTP" in the XMB's Network column, and the custom icon and Settings files (xmbitem.c) */

/* everything the plugin keeps on the memory stick: step logs, icon.rco, sysconf.rco, the boot marker and
 * the copies of the XMB's own files the icon tools start from (0.8.0; was PSP/GAME/pspftp) */
#define XMBFTP_DIR     "ms0:/SEPLUGINS/xmb-ftp"

#define XMBITEM_TOGGLE 1                                /* X on the item, no USB page: toggle the server */
#define XMBITEM_PAGE   2                                /* X on the item: the USB page opens as the FTP page */

void xmbitem_install(void);                             /* from module_start, before the XMB starts */
int  xmbitem_take_toggle(void);                         /* XMBITEM_*, once each time X was pressed on the item */
void xmbitem_copy_icons(void);                          /* once: the XMB's icon and Settings files to ms0 */
void xmbitem_settle(void);                              /* removes the boot marker once the XMB got going */
void xmbitem_flush(void (*line)(const char *fmt, ...)); /* writes what the hooks noted */
void xmbitem_note(const char *fmt, ...);                /* a line for the RAM log (safe in hooks) */
int  xmbitem_sysconf_rco(void);                         /* 1 if the Settings file is ours (sysconf.rco) */

#endif
