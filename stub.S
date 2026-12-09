# scePaf (the XMB's toolkit, paf.prx): its allocator, so vshmain owns our item like its own, and
# GetText, only to learn where paf's function is (xmbitem.c hooks its start); the allocator paf strings
# use (native.c sets the USB page's message the way sysconf does).
# Linked by the loader once paf.prx is up (before vshmain starts); xmbitem.c checks that before use.
	.set noreorder

#include "pspstub.s"

	STUB_START "scePaf",0x40090000,0x00040005
	STUB_FUNC  0x5E909060,sce_paf_private_malloc
	STUB_FUNC  0x3874A5F8,scePafGetText
	STUB_FUNC  0x77ADEAEB,scePafStrAlloc
	STUB_FUNC  0x9AF12ADC,scePafStrFree
	STUB_END
