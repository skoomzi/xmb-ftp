> **AI Usage Disclosure:** At the time of writing, most of the code and documentation were written by Claude
> (Anthropic's Claude Code, Opus 5.5) at the maintainer's discretion. The maintainer reviewed changes and tested
> every version on a real PSP-3001.
> [Regarding AI Usage](https://rentry.co/m2dwbwbz)

# XMB FTP

An FTP server for the PSP's memory stick, as an XMB plugin (`SEPLUGINS/pspftpd.prx`, 1.0.0), for a
PSP-3001 on firmware 6.61 with ARK.

**Connect to FTP** in the XMB's Network column (in LocationFree Player's place, highlighted by default)
opens the XMB's own USB Connection page as an "FTP Connection" page and starts the server: it connects with
the first saved network setting that works (or uses the XMB's connection). The page shows
`ftp://<address>/`, then "Connected" with a "△ Show Status" prompt once a client connects (△ shows the
address, the client and its last action). After an error, X tries again. O stops the server; the page
closes once it is fully off. Anonymous login, passive mode, the memory stick's root is the FTP root, one
client at a time.

## Build, install, test

| What | How |
|---|---|
| Build (WSL) | `wsl -d Ubuntu -e bash -lc 'cd /mnt/d/Projects/xmb-ftp && make'` |
| Check the import table | `python test/stubcheck.py pspftpd.elf` (must print `OK`) |
| Check the printf (WSL) | `test/mini_test.c` against glibc (prints `mini vsnprintf OK`) |
| Install over USB (stick as E:) | `.\install.ps1 -Drive E: -EnablePlugin` (verified by SHA-256, plugin line added to PLUGINS.TXT with a .bak, ejects) |
| Install over Wi-Fi | `.\install.ps1 -Ftp <address>` with the Connect to FTP page open (uploaded as .new, read back, swapped in); `-Icons <folder>` also uploads `icon.rco` and `sysconf.rco` to `SEPLUGINS/xmb-ftp/` |
| Read the step logs | `.\install.ps1 -Drive E: -Steps` or `-Ftp <address> -Steps` |
| Custom icons | `python tools/ftpicon.py topmenu_icon.rco icon.rco preview.png` and `python tools/titleicon.py sysconf_plugin.rco sysconf.rco`, from the copies the plugin leaves in `SEPLUGINS/xmb-ftp/`; then `.\install.ps1 -Ftp <address> -Icons <folder with the results>` and restart. They hold Sony's pictures: keep them on your own PSP |

The plugin loads at the next XMB start. If the XMB ever fails to start with it: hold START while powering
on (ARK skips plugins), then set the `pspftpd` line in `SEPLUGINS/PLUGINS.TXT` to off. A bad `icon.rco` or
`sysconf.rco` is set aside by itself after one failed boot (renamed to `*_failed.rco`).

## Files

| Path | What |
|---|---|
| `main.c` | Server on/off (item, page), network start/stop (only what it started), the FTP page's text, step log `ftpd.txt` |
| `xmbitem.c` | The "Connect to FTP" item: ARK's start-module handler re-points vshmain's AddVshItem and SetFocus calls, and the starts of ExecuteAction and paf's GetText (entry hooks with trampolines), at our functions, each calling what was there before (so ARK's xmbctrl items keep working). Signatures from ARK-4's xmbctrl. Also re-points vshmain at `icon.rco` / `sysconf.rco` (boot marker `icon.try`) and centres the boot icons on ours. What it found goes to `ftpd.txt` as `xmb:` lines |
| `native.c` | The FTP page: patches sysconf_plugin_module (6.61) as it loads so its USB Connection page starts no USB, shows our text, title and icon, and closes only once the server is off |
| `ftp_core.[ch]` | The FTP protocol (commands, transfers); copy of the PSP FTP app's |
| `mini.c` | The plugin's tiny libc (vsnprintf, memset, ...): it links without libc |
| `stub.S` | scePaf imports (allocator, GetText, paf strings) |
| `Makefile`, `exports.exp` | User-mode PRX, `-nostdlib -nostartfiles`, exports module_start/module_stop |
| `install.ps1` | Install over USB or Wi-Fi (verified), add the plugin line to PLUGINS.TXT, read the step logs |
| `test/stubcheck.py` | Checks that every import stub belongs to exactly one library entry |
| `test/mini_test.c` | Compares `mini.c`'s vsnprintf with glibc for every format the FTP code uses |
| `tools/rco.py` | Reads RCO files (header, entry tree, images; decodes Sony's RLZ compression, written from libLZR's description), encodes RLZ (with matches), and patches new images into the original images' slots (`patch_images`) |
| `tools/gim.py` | GIM pictures: read (all formats, swizzled or not), PNG out, write new pixels and palette into an existing index8 GIM |
| `tools/ftpicon.py` | Draws the item's icon (an up and a down arrow, shadow, glow) into LocationFree's slots (ET/FC/FL) of a copy of `topmenu_icon.rco` -> `icon.rco` |
| `tools/titleicon.py` | Draws the FTP page's title icon (two horizontal arrows) into the Initial Setup icon's slot of a copy of `sysconf_plugin.rco` -> `sysconf.rco` |

## Lessons (do not relearn)

- **Library order in the Makefile matters** (see the PSP FTP app's README): list only what the defaults
  lack, and run `test/stubcheck.py` after each build.
- **Plugin without libc:** `-nostdlib` also drops `libpspmodinfo`, which defines the module's
  import/export table labels (`__lib_ent_top` ...): link it explicitly. Without an exports file only
  `module_start` is exported, so `module_stop` would never run: `exports.exp` adds it.
- **If the XMB ever fails to start with the plugin:** hold START while powering on (ARK skips plugins), then
  set the `pspftpd` line in `SEPLUGINS/PLUGINS.TXT` to off.
- **The Network column holds at most 8 items with icons.** AddVshItem keeps their icons as indexes into vshmain's Network icon table (8 entries) in an 8-slot list with no bounds check, so a 9th item writes past it, and an icon name from another table shows a Network picture. A custom item there must take an existing item's place and icon slot.
- **The XMB's icon file must stay as Sony laid it out.** A copy with its tables in an RLZ "stored" stream and pictures appended uncompressed (valid RCO by the format's description) froze the XMB at boot. Change only the bytes inside existing image slots, RLZ-compressed (`tools/rco.py patch_images`).
- **The XMB's own pages can be borrowed.** Settings > USB Connection (ExecuteAction(2, 5)) is
  sysconf_plugin_module; with its USB start/stop skipped, sceUsbGetState answering "no cable", and its one
  centred text widget set through the widget's SetText (vtable slot 45), it becomes the FTP page. Its exit
  waits for the USB event thread (id at a sysconf global) to end: a stand-in thread must exist, and it can
  hold the page open (0.6.9). Its 100 ms update timer stops at O, so text set after that must be set directly.
- **Button symbols in XMB text** are plain Unicode: △ (U+25B3), ◀ ▶ draw as the buttons (0.6.6 test).

## License

CC0 1.0 Universal (public domain dedication): see [LICENSE](LICENSE). The icon tools work on copies of
Sony's own resource files, which are not part of this repository and stay on your own PSP.

## Credits

- **PSP-FTPD** by PSPKrazy and Raf, later versions by Zx-81
  ([PSP-Archive/PSP-FTPD](https://github.com/PSP-Archive/PSP-FTPD)), an FTP server app for the PSP: a source of
  inspiration. No PSP-FTPD code is included.
- **ARK-4's XmbControl** by Total_Noob, Frostegater and codestation
  ([PSP-Archive/ARK-4](https://github.com/PSP-Archive/ARK-4), `extras/modules/xmbctrl`, GPL-3.0):
  `xmbitem.c` finds vshmain's AddVshItem call and ExecuteAction with the same byte patterns XmbControl uses
  (`0x00063100` and `0x3A14000F`, and their offsets), and its XMB item record follows XmbControl's
  `SceVshItem` layout. No XmbControl code is included.
- **libLZR** by BenHur ([PSP-Archive/libLZR](https://github.com/PSP-Archive/libLZR), CC BY-SA 3.0):
  `tools/rco.py`'s RLZ decoder was written in Python from a step-by-step description of libLZR's decoder.
  No libLZR code is included.

## Changelog

The version history is in [CHANGELOG.md](CHANGELOG.md).
