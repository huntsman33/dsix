# Console setup: from a stock DSi XL to dsix

For Jack's **DSi XL, system 1.4.5A**, and the 16 GB SD card. Written 2026-11-30 from the current
[dsi.cfw.guide](https://dsi.cfw.guide/) pages. **That guide is the authority.** If a step here disagrees with it, follow the
guide and tell Claude so this page can be fixed. Each part below links to the guide page it summarises.

Time needed: about an hour. What you need: the DSi XL charged (or plugged in), the SD card, a Windows PC with an SD reader,
and [7-Zip](https://7-zip.org/).

> **Brick risk.** Only one step can brick the console: **installing Unlaunch (Part E)**, because it writes to the DSi's
> internal memory (NAND). The guide calls the risk minimal. Two things make it recoverable:
> the NAND backup from Part C, kept in two places off the card, and not skipping or reordering steps.
> Nothing in dsix itself ever writes the NAND.

What you'll have at the end:

| Part | Result |
|---|---|
| A | A correctly formatted SD card |
| B, C | Memory Pit exploit working, and a **NAND backup** saved on your PC |
| D | TWiLight Menu++ on the card |
| E | Unlaunch installed (boots straight into TWiLight Menu++) |
| F | BIOS and firmware dumps, so melonDS can run in **DSi mode** |
| G | dsix running in melonDS DSi mode |
| H | dsix running on the real DSi XL |
| I | Wi-Fi firmware installed, so the DSi's Wi-Fi chip works |

---

## A. Format the SD card ([guide](https://dsi.cfw.guide/sd-card-setup.html))

This wipes the card. Yours is empty, so nothing is lost.

1. Don't use Windows' built-in format. Download **sdFormatWindows**:
   <https://github.com/flashcarts/sdFormatWindows/releases/latest/download/sdFormatWindows.exe>
2. Right-click it, then choose **Run as administrator**. Select the SD card's drive (E:), keep the default settings (a 16 GB card needs
   nothing changed), then press **Format**.
3. Optional but worth it: test the card with h2testw (**Write + Verify**, all available space), as the guide describes.
   It should say "Test finished without errors". Delete the `.h2w` files afterwards.

## B. Memory Pit, the exploit ([guide](https://dsi.cfw.guide/launching-the-exploit.html))

1. Download dumpTool's `boot.nds`: <https://dsi.cfw.guide/assets/files/dumptool/boot.nds>
   Copy it to the **root** of the card, named exactly `boot.nds` (not `boot (1).nds`).
2. Put the card in the DSi and power on while holding **A + B**. If you see the normal DSi Menu, Unlaunch isn't installed,
   so carry on. (You expect this, since your console is stock.)
3. Open **Nintendo DSi Camera** and finish the tutorial if it asks. Open the album with the big button on the right.
   **Write down whether a Facebook icon** appears next to the star, clubs and heart icons.
4. Still in the Camera app, press the **SD Card** icon (top right). This creates the folder `private/ds/app/484E494A/` on the card.
   Power off, then put the card in the PC.
5. In `private/ds/app/484E494A/`, rename the existing `pit.bin` to `tip.bin`.
6. Download the right `pit.bin` and put it in that folder, named exactly `pit.bin`:
   - **Facebook icon present:** <https://dsi.cfw.guide/assets/files/memory_pit/768_1024/pit.bin>
   - **No Facebook icon:** <https://dsi.cfw.guide/assets/files/memory_pit/256/pit.bin>
7. Make sure there is **no `DCIM` folder** on the card, and don't take photos from now on (that breaks the exploit).
8. Card back in the DSi. Open the Camera, press the SD Card icon, then open the album. The screen flashes magenta and
   **dumpTool** starts.
   - A green top screen means `boot.nds` is missing from the card root.
   - If nothing happens, check you used the right `pit.bin` for the Facebook-icon check.

## C. NAND backup ([guide](https://dsi.cfw.guide/dumping-nand.html))

1. In dumpTool, press **A** to dump the NAND. It takes about 7 minutes. Press **START** to exit when it's done, then power off.
2. On the PC, there is now a folder named `DT` followed by numbers at the card root, holding `nand.bin` and `nand.bin.sha1`.
   The `.sha1` won't match `nand.bin`, and that's expected: dumpTool adds a 64-byte footer with your console's ID.
   **Keep this footer version.** melonDS needs it.
3. **Copy the whole `DT…` folder to your PC, and to a second place** (cloud drive or USB stick). Then delete it from the card.
   This backup is your recovery path if anything goes wrong in Part E. It's also private to your console, so never upload it
   anywhere public, including this repo (`.gitignore` blocks `nand*` names).

## D. TWiLight Menu++ ([guide](https://dsi.cfw.guide/installing-twilight-menu.html))

1. Download <https://github.com/DS-Homebrew/TWiLightMenu/releases/latest/download/TWiLightMenu-DSi.7z> and extract it **with 7-Zip**.
   Windows Explorer's extractor fails on this archive.
2. Delete `boot.nds` (dumpTool) from the card root.
3. From the extracted `TWiLightMenu-DSi` folder, copy `_nds`, `BOOT.NDS` and `roms` to the card root.
   Skip `title`, which is only for hiyaCFW.
4. Card in the DSi. Launch Memory Pit as in B.8 (Camera, SD Card icon, album). TWiLight Menu++ starts. Pick a language and region.

## E. Unlaunch ([guide](https://dsi.cfw.guide/installing-unlaunch.html)) ⚠ the one NAND write

Before you start, check that the Part C backup is on your PC and the battery is charged (or plugged in).

1. Download <https://github.com/edo9300/unlaunch-installer/releases/latest/download/unlaunch-installer.dsi> (the guide's
   "Safe Unlaunch installer") and copy it anywhere on the card.
2. **System version check:** yours is 1.4.5, so **no system update is needed**. Only 1.4.2 needs updating first. Don't update otherwise,
   because the guide warns that updates occasionally brick consoles.
3. Launch TWiLight Menu++ through Memory Pit, then start **unlaunch-installer.dsi** from it.
4. Press **A** at the warning. Leave the options at their defaults, choose **Install unlaunch**, then press **A**.
5. When it finishes, press **A**, then **POWER** to reboot. Success is Unlaunch's file menu.
   If you get a black screen, **don't power-cycle repeatedly or try other fixes**. Stop and follow the guide's Troubleshooting page.
6. Configure: power on holding **A + B** to open Unlaunch, then **OPTIONS**. Set **NO BUTTON** to **TWiLight Menu++**
   (`sdmc:/BOOT.NDS`), and set a button (for example **BUTTON B**) to **Launcher** so you can still reach the normal DSi Menu.
   Choose **SAVE & EXIT**.
7. Tidy up (optional, from the guide): delete `unlaunch-installer.dsi`. In `private/ds/app/484E494A/`, delete `pit.bin` and rename
   `tip.bin` back to `pit.bin`.

From now on, powering on goes straight to TWiLight Menu++.

## F. BIOS and firmware dumps for melonDS DSi mode

melonDS needs four files from your console for DSi mode: the DSi ARM9 BIOS (64 KB), the DSi ARM7 BIOS (64 KB), the DSi firmware
(128 KB), and the NAND image with its footer (about 240 MB, which you already have from Part C).

1. Download melonDS's dumper, <https://melonds.kuribo64.net/downloads/dsibiosdumper.7z>, linked from the
   [melonDS FAQ](https://melonds.kuribo64.net/faq.php). Extract it with 7-Zip and copy the `.nds` inside to the card.
2. Start it from TWiLight Menu++ and follow its prompts. It writes the BIOS and firmware files to the card.
   Note the file names it uses; we expect `bios9i.bin`, `bios7i.bin` and a firmware file, but the dumper decides.
3. Copy them to a private folder on your PC, for example `Documents\dsi-dumps\`, next to a **copy** of `DT…\nand.bin`.
   melonDS writes to its NAND file every time it starts, so give it a copy and keep the original backup untouched.

These files are private, like the NAND backup. Never upload them.

## G. dsix in melonDS (DSi mode)

1. Download the latest DSi build from the repo's **Actions** tab (the newest green `build` run, artifact `dsix-dsi-…`), and unzip it.
   It contains the ROM (`dslinux-dsimode-ci-…-uc3.nds`), `linux/ROOTFS.IMG`, `linux/DSILOG.TXT` and `dsisd.img`.
   `dsisd.img` is a ready-made SD card image for melonDS, holding the same `linux/` folder.
2. In melonDS, open **Config > Emu settings**:
   - **General:** Console type **DSi**. Tick **Boot game directly**.
   - **DSi-mode:** set DSi ARM9 BIOS, DSi ARM7 BIOS, DSi firmware and DSi NAND to the files from Part F (the NAND is your copy).
   - **DSi-mode > SD card:** enable it, set the image to `dsisd.img`, and leave read-only off.
3. **File > Open ROM**, then pick `dslinux-dsimode-ci-…-uc3.nds`. Don't use **System > Boot firmware**: that starts your NAND's
   Unlaunch, which needs an SD image with 32 KiB clusters (builds from 2026-12-01 on have them; older ones show "Clusters too small").
4. Expected: a boot log, then a **self-test** where `RAM`, `SD`, `CLK`, `CONF` and `ROOT` all say **PASS**, then the desktop
   on the top screen. The bottom screen is a trackpad plus keyboard. Tap **Desk** for the desktop, or use the Terminal from the Start menu.
5. Try `cat /proc/meminfo` in a terminal. `MemTotal` should be about 12 MB or more (the 16 MB build).

## H. dsix on the real DSi XL

1. Card in the PC. Create a folder `linux` at the card root.
2. Copy `linux/ROOTFS.IMG` and `linux/DSILOG.TXT` from the artifact into it. **Copy each as one file and don't edit them on the
   PC afterwards.** Linux finds their position on the card at boot and is only allowed to touch those two files.
3. Copy `dslinux-dsimode-ci-…-uc3.nds` to the card root (or `roms/nds/`).
4. Make sure the card's write-protect slider is **unlocked**. Eject the card safely, then put it in the DSi.
5. Power on. In TWiLight Menu++, start the dsix ROM. Expected: the same self-test and desktop as in G.
6. To turn it off, use **Start > Shut down**, not the power button. The root image has no journal, so a hard power-off can
   leave it needing a repair.

## I. Wi-Fi firmware (needed once, for Wi-Fi)

The DSi's Wi-Fi chip needs Nintendo's firmware, which can't ship with dsix. Without it, `ifconfig wlan0` shows the interface down with
MAC `00:00:00:00:00:00`, and `ping` fails with "error 101" (network unreachable). The firmware comes from your own NAND backup.

1. Install **ninfs** (<https://github.com/ihaveamac/ninfs/releases>, the Windows installer). It opens a NAND backup like a drive.
2. Mount a **copy** of `DT…\nand.bin` with ninfs, choosing the DSi NAND type (it needs the dumpTool footer, which your backup has).
   The mounted drive shows the decrypted partition as `twl_main.img`, unless your ninfs version shows folders directly. Open that image
   with 7-Zip (it reads FAT images), go to `title\0003000f\484e4341\content\`, and extract the `.app` file there (about 98 KB,
   title "HNCA", Wi-Fi firmware) to your private dumps folder. Unmount.
3. Writing it into `ROOTFS.IMG` needs Linux's ext2 tools. On Windows, use WSL: in PowerShell as administrator, run `wsl --install`,
   reboot, then in the Ubuntu window run `sudo apt install -y e2fsprogs python3 git`.
4. With the card in the PC (say it's drive E:), in Ubuntu:

   ```
   git clone https://github.com/huntsman33/dsix.git && cd dsix
   scripts/add-dsi-wifi-fw.sh -i /mnt/e/linux/ROOTFS.IMG "/mnt/c/Users/<you>/Documents/dsi-dumps/<file>.app"
   ```

   It checks the file's internal SHA-1 sums before writing, and prints `in ROOTFS.IMG: /usr/lib/firmware/dsi-wifi.bin (… bytes)`.
5. Eject the card safely, boot dsix, then use **Network > Wi-Fi**, **Scan**, pick your network, and **Connect**. Expect up to a minute or
   two for the first connect.

Keep the `.app` private like the dumps. Never upload it.

## What to send back

For each of G and H, send whether you got to the self-test, the desktop and a terminal, plus a **photo or screenshot of the
self-test**. If anything fails, also send `linux/DSILOG.TXT` from the card (after H) and a photo of the screen.
If Part B, C or E behaves differently from this page, tell Claude what you saw before going further.
