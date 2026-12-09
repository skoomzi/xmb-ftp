# pspftpd.prx - PSP FTP as an XMB plugin (user-mode PRX, no libc). Build in WSL:  make
TARGET = pspftpd
OBJS   = main.o xmbitem.o native.o ftp_core.o mini.o stub.o

# ftp_core.[ch]: the FTP protocol, a copy of the PSP FTP app's (D:/Projects/pspcal/pspftp); keep the two in step

BUILD_PRX = 1
PRX_EXPORTS = exports.exp
PSP_FW_VERSION = 660

# -fno-builtin and no loop-to-memset patterns: everything libc-like comes from mini.c
CFLAGS  = -Os -G0 -Wall -Wextra -fno-builtin -fno-tree-loop-distribute-patterns -I.
ASFLAGS = $(CFLAGS)

# No libc, no crt0: the module starts at module_start. -lpspuser has the kernel's user-mode libraries
# (threads, files, memory). build.mak adds -lpspdisplay -lpspctrl -lpspnet -lpspnet_apctl.
# -lpspsystemctrl_user: ARK's sctrlHENSetStartModuleHandler (xmbitem.c). stub.S: scePaf.
LDFLAGS = -nostartfiles -nostdlib
LIBS    = -lpspnet_inet -lpsputility -lpsppower -lpspsystemctrl_user -lpspuser -lpspmodinfo -lgcc

PSPSDK = $(shell psp-config --pspsdk-path)
include $(PSPSDK)/lib/build.mak
