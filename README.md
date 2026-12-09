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

Standalone: split out of the PSP FTP app's folder (`D:\Projects\pspcal\pspftp`) on 2026-12-08. `ftp_core.[ch]`
is a copy of that app's FTP protocol code: keep the two in step. The app is no longer on the PSP: everything
the plugin uses lives in `SEPLUGINS`: the plugin itself and its folder `SEPLUGINS/xmb-ftp/` (step logs
`ftpd.txt` / `ftpd_prev.txt`, `icon.rco`, `sysconf.rco`, boot marker `icon.try`, and the copies of the XMB's
own `topmenu_icon.rco` / `sysconf_plugin.rco` that it makes on its first start, for the icon tools).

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

- **ARK-4's XmbControl** by Total_Noob, Frostegater and codestation
  ([PSP-Archive/ARK-4](https://github.com/PSP-Archive/ARK-4), `extras/modules/xmbctrl`, GPL-3.0):
  `xmbitem.c` finds vshmain's AddVshItem call and ExecuteAction with the same byte patterns XmbControl uses
  (`0x00063100` and `0x3A14000F`, and their offsets), and its XMB item record follows XmbControl's
  `SceVshItem` layout. No XmbControl code is included.
- **libLZR** by BenHur ([PSP-Archive/libLZR](https://github.com/PSP-Archive/libLZR), CC BY-SA 3.0):
  `tools/rco.py`'s RLZ decoder was written in Python from a step-by-step description of libLZR's decoder.
  No libLZR code is included.

## History

Versions 0.3.0-0.7.1 were built in the PSP FTP app's folder (`pspftp/vsh`); the app's own versions are in
its README.

| Version | Result |
|---|---|
| 0.3.0 | FTP protocol moved to `ftp_core.c` (app unchanged in behaviour, PC test passes). New XMB plugin `vsh/pspftpd.prx`: L+R+SQUARE on/off, saved network settings or the XMB's connection, status at the bottom of the XMB, step log `ftpd.txt`. Built and checked (imports, printf); **works on the PSP** (2026-12-08: FTP ON from the XMB, joined setting 1, 1 MB up ~230 KB/s / down ~210 KB/s, identical read-back) |
| 0.4.0 | Plugin: "Connect to FTP" item in the Game column, just above Saved Data Utility (X toggles; label shows `FTP ON  ftp://<address>/` while on). Combo kept. Built, import tables OK, PC test passes; installed 2026-12-08, **not yet tried on the PSP** |
| 0.4.1 | **Works on the PSP (2026-12-08):** X on the item turned FTP on, off, on again; clean network shutdown each time; the log confirmed xmbctrl takes over the AddVshItem call after us and our ExecuteAction entry hook stays. **0.4.0 on the PSP:** the item appeared with its label (above Saved Data Utility), but X did nothing. Its log: our hooks went in, then ARK's xmbctrl patched vshmain *after* us (not before, as ARK-4's source suggested), re-pointing the ExecuteAction calls at its own code, which calls the original directly. That bypassed our hook; xmbctrl probably also skipped its own text hook because we'd changed the import. 0.4.1 hooks the **start** of ExecuteAction and of paf's GetText (first two instructions moved to a trampoline), so every route reaches us whoever patches first; vshmain's import is no longer touched. The log also has the first 8 ExecuteAction calls and, after 3 s, what the patched places look like. Built, stubs OK; installed 2026-12-08, **not yet tried** |
| 0.4.2 | Item moved to the top of the **Network** column (inserted before that column's first item; PSN column as fallback), copying that item (Online Instruction Manuals) as its template. **PSP: froze as the XMB loaded** (recovered with START held). Log: hooks went in, then nothing (the columns are built faster than the RAM log is flushed) |
| 0.4.3 | Same Network position, but the item is built from Saved Data Utility's entry (the template that worked in 0.4.1). The insertion is logged straight to the file (`xmb!` lines: both entries' fields, AddVshItem's results), so a freeze there leaves a trace. **PSP: froze at the same spot.** File log: our item went in fine (AddVshItem returned 0, Online Instruction Manuals then 1), both entries' fields identical apart from id/action/icon, then the XMB froze later: the Network column seems to depend on its items' count or positions |
| 0.4.4 | Item back in the Game column (works). Once, the plugin saves vshmain's code and data from memory to `PSP/GAME/pspftp/vshmain.bin`, to read on the PC what the Network column needs. **Ran fine** (item works in the Game column; dump fetched to the scratchpad, 355 KB) |
| 0.4.5 | From the dump: vshmain keeps each column as a sorted linked list (no fixed slots), but finds things in the Network column **by position**: Remote Play's index, and the column's default highlight (Internet Browser), whose index it counts from its built-in item table, not from the column. So the item now goes at the **end** of the Network column (added when the XMB moves on to the PSN column), shifting nothing, and the call that sets the Network column's default highlight (`lw a2,92(sp); jal SetFocus; li a1,6`, one match in 6.61) is hooked to point at our item. **PSP: froze too**, although the item went in at position 8 (the end) and the next column's first item went in fine, so shifted positions weren't it |
| 0.4.6 | Network column, last try (user's choice): the item takes id **39** (msg_1seg, in vshmain's 54-entry table and in the Network id range 32-41, not added on this PSP) instead of 86, and keeps its Network neighbour's action (22) instead of Settings' 2. Every step after the insertion (later items, highlight calls, first label lookups, a heartbeat for 20 s) goes straight to `ftpd.txt`. **Works on the PSP (2026-12-08):** item at the end of the Network column (position 8), highlighted when the column opens, X starts/stops the server, no freeze. So the freeze was our id (86, beyond vshmain's 54-entry item table) and/or action 2 in that column |
| 0.4.7 | Custom icon, step 1: the plugin copies the XMB's icon file (`flash0:/vsh/resource/topmenu_icon.rco`) once to `PSP/GAME/pspftp/topmenu_icon.rco`. Plan: replace 1Seg's icon (DS/DX/EC: image, shadow, glow; never shown on this PSP) in that copy with an upload arrow, and have the plugin point vshmain's path string at the copy. **PSP: copy failed**, `8001000D` (flash0 refused to user level) |
| 0.4.8 | Copy with `sctrlKernelSetUserLevel(8)` (ARK; restored right after). Custom icon loading built in: if `PSP/GAME/pspftp/icon.rco` exists and starts with `\0PRF`, vshmain's `flash0:/vsh/resource/topmenu_icon.rco` string is re-pointed at it before vshmain starts and the item uses 1Seg's icon names (DS/DX/EC). Without the file nothing changes. Installed 2026-12-08; the copy worked. The icon: `python tools/ftpicon.py topmenu_icon.rco icon.rco preview.png` (an upload arrow over a tray and "FTP"; shadow and glow made the way Sony's are), then upload icon.rco to `PSP/GAME/pspftp/` and restart. **PSP: that first icon.rco froze the XMB at boot** (it stored the tables as an RLZ "stored" stream and the pictures uncompressed; the plugin log shows vshmain never got to adding items) |
| 0.4.9 | `tools/rco.py` gains an RLZ encoder and `patch_images()`: the new pictures are compressed into the original pictures' own slots, so `icon.rco` is Sony's file byte for byte apart from them. Boot marker: `PSP/GAME/pspftp/icon.try` is set when a boot uses icon.rco and removed once the XMB draws our label (or 30 s after its items were built); a boot that still finds it renames icon.rco to `icon_failed.rco` and starts without it, so after a freeze a plain power cycle is enough (a second one if the first was with START held). Installed with the new icon.rco 2026-12-08. **PSP: no freeze, but the item showed the Internet Browser icon**: vshmain's icon name table gives 1Seg's pictures (DS/DX/EC) a model mask 0x3FE and region mask 0x08 (Japan), so they are never loaded on this PSP |
| 0.4.10 | With icon.rco in use, the plugin also sets 1Seg's icon table entry (`"DS" "DX" "EC"`, models, regions; 20 bytes) to all models (0x7FF) and all regions (0xFFFFFFFF). **PSP: still the browser icon** (the masks are not what gates it: the name lookup ignores them) |
| 0.4.11 | Diagnostic: once the XMB drew our label, `ftpd.txt` gets `icon store` lines: what vshmain's icon loader holds for 1Seg's pictures (ours), the camera's and the browser's, to see whether ours loaded. Installed 2026-12-08. **PSP: ours loaded fine.** The real cause: AddVshItem records Settings and Network items' icons as an index into one table (Network: table 3, which has exactly the 8 Network items' pictures) in a fixed 8-slot list; our 9th item's index lands one past its end, on the Settings list's count. Fix planned: hide one Network item and give ours its icon slot |
| 0.4.12 | "Connect to FTP" takes **LocationFree Player's place** (user's choice): when the XMB adds that item the plugin adds ours instead, built from its entry (same id, position and icon names ET/FC/FL; Online Instruction Manuals' action), so the Network column keeps its 8 items. Still the default highlight. `tools/ftpicon.py` now replaces ET (50x50), FC (30x30 shadow) and FL (66x66 glow). Appends at the end only if the column has no LocationFree Player and fewer than 8 items. The 1Seg changes and the diagnostic are gone. Installed with the new icon.rco 2026-12-08. **PSP: works** (item in LocationFree Player's place with the custom icon). Icon then redrawn as an up and a down arrow, no text (user's request) |
| 0.5.0 | **FTP page**: "Connect to FTP" opens a full-screen page like USB Connection's and starts the server; O goes back to the XMB and stops it; after an error X tries again. The XMB gets no buttons while the page is up (its modules' pad import stubs are wrapped; only button bits are hidden). The page is drawn over each XMB frame before it is shown (sceDisplaySetFrameBuf wrapped), so it does not flicker. L+R+SQUARE still runs the server in the background with the bottom line. Installed 2026-12-08 |
| 0.5.1 | Diagnostic build toward a native-looking page (reusing the XMB's USB Connection page): logs every XMB action, the text keys asked after each action with their text, and the modules started after the XMB with their USB-related imports; dumps the sysconf module once to PSP/GAME/pspftp/ (keep it local: it is Sony firmware). The FTP page itself is unchanged |
| 0.6.0 | **Native FTP page**: "Connect to FTP" opens the XMB's own USB Connection page (wave background, title bar, clock, battery, O Back) titled "FTP Connection", with the FTP address as its message. The page's USB start and stop are skipped while it is the FTP page, so the Memory Stick is never offered to a PC; O closes it and stops the server. Settings > USB Connection still works normally. Falls back to the 0.5.0 page if the Settings module is not the expected one. Installed 2026-12-08 |
| 0.6.1 | Fixes the FTP page hanging on exit (the page waits for a USB helper thread that the skipped USB start used to create; the plugin now creates a stand-in). The previous start's log is kept as ftpd_prev.txt, so a hang can be traced after a restart. Works on the PSP (2026-12-08) |
| 0.6.2 | The FTP page's message is just the address ("Any user name, no password" dropped); diagnostics removed; copies the Settings resource file (sysconf_plugin.rco) to PSP/GAME/pspftp/ once |
| 0.6.3 | **FTP title icon**: two horizontal arrows in the FTP page's title bar instead of the USB symbol. The plugin loads PSP/GAME/pspftp/sysconf.rco (made by tools/titleicon.py from the copied file; only the Initial Setup page's title icon slot differs) in place of the flash0 file and asks for that picture while the page is the FTP page; Settings > USB Connection keeps its USB icon. Delete sysconf.rco to go back to Sony's file. Works on the PSP (2026-12-08) |
| 0.6.4 | At boot the Network column now loads the pictures around "Connect to FTP" (the XMB centred them on Internet Browser, its stock default, so the top items had no picture at first). The item's label is always "Connect to FTP": the XMB keeps the label it last read, so a status there went stale. Installed 2026-12-08 |
| 0.6.5 | Lighter shadow under the item icon. The FTP page says "Connected" once a client connects, with a "Triangle: Show Status" prompt; TRIANGLE shows the address, the client and its last action, and hides them again. Works on the PSP (2026-12-08) |
| 0.6.6 | Test build: the page text can now hold any character, and while no client is connected the FTP page shows a numbered row of candidate button symbols to see which ones the XMB font draws. Installed 2026-12-08 |
| 0.6.7 | The FTP page prompt uses the triangle button symbol: "△ Show Status" / "△ Hide Status" (U+25B3, which the 0.6.6 test showed the XMB font draws). Test row removed. Installed 2026-12-08 |
| 0.6.8 | The status view no longer repeats "connected: <client>" (the line under "Connected" names it). The status lines at the bottom of the XMB (OSD) are off (OSD_ON in vsh/main.c), so L+R+SQUARE now works without on-screen feedback. Works on the PSP (2026-12-08) |
| 0.6.9 | After O the FTP page stays up, saying "Stopping the FTP server...", until the server and network are fully off (at most 20 s), then closes: the page's USB event thread stand-in now ends only then, and the XMB waits for that thread. Works: the page closed 2.2-2.6 s after O (8 s once), always with the server off first; the message did not change (fixed in 0.6.10) |
| 0.6.10 | "Stopping the FTP server..." now shows after O: the page's own update timer stops at O, so the plugin sets the text itself. The memory stick activity after the page closes is most likely the XMB re-reading the stick, as after USB mode. Installed 2026-12-08 |
| 0.7.0 | Clean-up after 0.6.10 was confirmed ("It's perfect!"). Removed the 0.5.0 full-screen fallback page (`screen.c`: it wrapped every XMB module's pad and display imports from boot on) and the OSD drawing (overlay thread, `overlay.o` in the plugin); if the USB page can't be used, X on the item now toggles the server like L+R+SQUARE. Removed the boot diagnostics (48-item list, vshmain.bin dump, heartbeat, ExecuteAction and label logging, glyph probe, and a file write per XMB item added after ours during boot). Server code split into small functions; the item's label and the page title are built once. Plugin 56,230 -> 41,102 bytes. Works on the PSP (2026-12-08: boot, item, page, server, client; boot log 14 lines instead of ~70) |
| 0.7.1 | L+R+SQUARE no longer toggles the server (user's request): the Connect to FTP item is the only way in. 40,670 bytes. Works on the PSP (2026-12-08) |
| 0.8.0 | Plugin only: everything it keeps on the memory stick moved from `PSP/GAME/pspftp/` (the app's folder) to `SEPLUGINS/xmb-ftp/` (one `XMBFTP_DIR` in xmbitem.h; the new paths are checked at compile time to fit over vshmain's flash0 path strings). `install.ps1 -Icons`. The PSP FTP app and its folder were removed from the PSP (backed up on the PC first). 40,934 bytes. Works on the PSP (2026-12-08: log, icons, boot marker and the XMB file copies all in SEPLUGINS/xmb-ftp) |
| 1.0.0 | First release (github.com/skoomzi/xmb-ftp): 0.8.0 renumbered, no code changes; CC0 1.0 license, credits for ARK-4's XmbControl and libLZR. |
