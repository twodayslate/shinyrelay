# Shiny Relay user guide

The Shiny Relay firmware carries your Chromatic's link cable over Wi-Fi. Two players on the
same Wi-Fi can play link games with no cable. With a free Shiny Gen account you can also
play over the internet.

This guide is for Shiny Relay firmware 0.17.10 (console chip 18.21). Menu names match that
version.

## Contents

1. What you need
2. Check your firmware version
3. Install in your browser (recommended)
4. Install with the desktop app (alternative)
5. During the install: what to expect
6. Check that it worked
7. Set up Wi-Fi
8. The menus
9. Playing
10. Games, and Shiny Gen GBC games with the app
11. Power and battery
12. Updating the Shiny Relay firmware
13. Going back to stock
14. If something goes wrong
15. Troubleshooting
16. Known issues
17. Privacy
18. Safety, warranty and your risk
19. Help and changes

## 1. What you need

* A ModRetro Chromatic.
* Power: the Rechargeable Power Core charged, or 3 fresh AA batteries of the same kind, or
  USB power. The install itself runs on USB power, but keep a charged battery in too.
* A USB-C data cable (a charge-only cable will not work) and a computer:
  * Browser install: desktop Chrome or Edge on macOS, Windows or Linux (see the notes in
    section 3 for Windows and Linux).
  * Desktop app: a Mac with Python 3.10 or newer (Linux works too; Windows is not supported
    yet).
* A 2.4 GHz Wi-Fi network. The Chromatic's Wi-Fi chip does not do 5 GHz.
* For internet play: a Shiny Gen account (https://shinygen.ai).

## 2. Check your firmware version

Press MENU, go to SYSTEM, and choose FIRMWARE. Press A for details. Stock firmware shows
ModRetro's version numbers (for example MCU 0.13.x, FPGA 18.8). After the install the details
show three rows: MCU:, the whole firmware version (for example v1.1.13) on a row of its own,
and FPGA v18.36. The installer page calls these "Shiny Relay firmware 1.1.13" and "console chip
18.36". (Older releases added "(dbg)" after the FPGA version; 1.1.12 and newer do not.)

SYSTEM also has a CUSTOM page (Shiny Relay 1.1.12 and newer) for firmware you made at
shinyrelay.com/custom-firmware. Not linked yet: it shows a short address and a code to link this
Chromatic. Linked: it shows this Chromatic's ID, and A (CHECK FOR BUILD) looks for the build you
sent; on a custom build, B (BACK TO OFFICIAL) returns to the official Shiny Relay. UPDATE only ever
offers official releases.

## 3. Install in your browser (recommended)

Open **shinyrelay.com/install** in desktop Chrome or Edge. The page walks you through its
steps; the step you are on is outlined, finished steps get a check mark, and only one big
button is active at a time.

1. **Connect.** Switch the Chromatic ON and plug it in (only one Chromatic). The Chromatic
   shows up as two devices, so you click **Connect** twice and Chrome asks once each time:
   * first click: pick **Chromatic - Player 01** (on a Mac it can also read
     `cu.usbmodem...`, on Windows `COM3` or similar), then Chrome's Connect button;
   * second click: pick **GWU2X** (the part of the Chromatic that holds its console chip).
   The page shows a small picture of each list with the right row highlighted. Chrome
   remembers both, so next time you may not be asked again.
   For a few seconds after the page opens, and after the first part, the button shows
   **Getting ready . . .**: the second list is more reliable once the USB devices have
   settled. Chrome's list can take several seconds to show GWU2X: wait before you close it.
   If GWU2X was not in the list (seen a few times on real Chromatics), unplug the USB cable
   for 5 seconds, plug it back in, then click **Connect** again; switching the Chromatic
   off and on also helps. **Reconnect / use a different Chromatic** (under step 1,
   on every later step) makes the page forget both devices and start again at Connect, for
   example after a replug or to switch to another Chromatic.
2. **Check.** Reads which Chromatic this is and which firmware it has. Writes nothing. If
   anything does not match a Chromatic we tested, it stops and says why.
   **Only wanted to check?** Click **That's all I needed** under step 3. Nothing is
   changed and you can unplug the Chromatic.
3. **Back up** (the first part of installing; recommended, but you can skip it). Three
   choices:
   * **Back up my Chromatic.** Type `BACKUP` when asked. The page first makes sure both connections are the same
     Chromatic (its screen goes dark for a moment), then copies both firmware chips (about
     9 minutes; the screen goes dark and the game stops meanwhile, which is normal). Then
     it asks you to save **3 files**, one click each: `...-backup.json`,
     `...-esp32_flash_4MB.bin`, `...-fpga_flash_4MB.bin`. Pick a normal folder on your
     computer (not a cloud-synced or network folder). The page reads each saved file back
     and checks it. Chrome may save them straight to its download folder without asking
     (the folder set in Chrome's settings, for example Downloads or Documents); the page
     cannot see which folder, so look there first, and move all 3 into one folder you keep. A backup changes nothing on the Chromatic. If you only wanted the
     backup, click **Stop here, I only wanted the backup** in step 4.
   * **I already have my backup.** Choose the 3 files you saved before from THIS
     Chromatic. The page checks that they belong to it (the same Wi-Fi chip address and
     chip IDs), that they were made with the firmware it has now, and that none is damaged
     or the wrong size; if not, it says why in plain words. A backup from before an update
     is refused for the install (keep it anyway: it still holds the firmware you had then).
     This is also the way after a reload or on another day: the page never makes you back
     up again when you already have a backup of what is on the Chromatic now.
   * **Skip backup (not recommended).** Read the warning and type `NO BACKUP`. See
     "Skipping the backup" below.
4. **Install.** Click **Install Shiny Relay** and type `INSTALL` when asked. The page
   makes sure both connections are still the same Chromatic, then writes the new firmware,
   reads every byte back, restarts the Chromatic and checks the versions (about 4 minutes;
   with your backup files it first checks that the console chip still holds what is in
   them, and without a backup it first reads the console chip to check the write
   against). A red banner says **Do not unplug or switch off your Chromatic** while it
   writes. With a backup, a failed check puts the previous firmware back by itself.
   If you stop at the typed word, the page says **Stopped before installing. Your backup
   is saved.** and **Install now** uses the same backup; it is not made again.
5. **Wi-Fi (optional).** Easiest on the Chromatic (section 7), or type it on the page.

**Skipping the backup.** Without a backup this page cannot put your Chromatic's current
firmware back by itself, and its settings memory (saved Wi-Fi networks) is not copied
either. If the install fails, the page writes the new firmware again instead of going
back. If the Chromatic no longer shows up as "Chromatic - Player 01", **Rescue without a
backup** (under "Put my old firmware back") puts the installer's own console chip
firmware on over GWU2X, and then Install can finish. The Wi-Fi chip cannot be damaged by a
failed write (its start-up code is in read-only memory), so a Wi-Fi chip write can always
be run again. To go back to official firmware without a backup, use ModRetro's Chromatic
Firmware Updater (MR Updater): it says a Chromatic with Shiny Relay is "up to date"
(our version numbers are higher), so click **Update anyway**. On our test Chromatic that
put ModRetro's firmware back on both chips. It installs ModRetro's newest firmware, not a
copy of what yours had.

**One Chromatic at a time.** Every Chromatic has the same names in Chrome's lists (two
plugged in show two identical **GWU2X** entries), so the page cannot tell them apart by
name. Before it reads a backup or writes anything, it stops the console chip through the
GWU2X it was given and checks that the serial port it was given goes away and comes back
(the serial port is part of the console chip). If the two belong to different Chromatics
it stops with **Two Chromatics are connected.** Unplug the other one, reload and connect
again.

Each step asks for its own word: `BACKUP` to back up, `INSTALL` to install, `NO BACKUP` to
skip the backup, `RESTORE` and `RESCUE` under "Put my old firmware back". Capital or small
letters both work, and spaces before or after do not matter.

When it says **Done**, the page lists what to do next on the Chromatic.

**Keep your backup private.** The 3 files hold your Chromatic's settings memory, including
the Wi-Fi password saved on it. Keep them together, keep them to yourself, and do not post
them anywhere. You need them to go back to stock (section 13).

Notes:

* The page runs entirely in your browser. Nothing is uploaded; the firmware files come from
  the same page and are checked against fixed hashes before use.
* Safari, Firefox and phones cannot talk to USB devices like this; the page says so and
  tells you what to use.
* If something goes wrong, the page says what happened in plain words and what to do next.
  The technical log is under **Details** (it never contains your Wi-Fi password); **Save
  log** saves it for a support request.
* Windows: the browser needs the WinUSB driver on the GWU2X device to reach it. Install it
  with Zadig (choose GWU2X, WinUSB). This can stop Gowin's own programmer from seeing it
  until you switch the driver back. If you do not want that, use a Mac or Linux computer.
* Linux: allow your user to open GWU2X with a udev rule:
  `SUBSYSTEM=="usb", ATTRS{idVendor}=="33aa", ATTRS{idProduct}=="0120", MODE="0660", TAG+="uaccess"`,
  and add yourself to the `dialout` group for the serial port. Log out and in again.

## 4. Install with the desktop app (alternative)

1. Install openFPGALoader: `brew install openfpgaloader` (needs Homebrew, https://brew.sh).
2. Unzip the installer. Switch the Chromatic ON and plug it in.
3. Double-click `Shiny Relay Installer.command`. If macOS says it cannot be opened,
   right-click it, choose Open, then Open again.
4. Choose `1` to check (writes nothing), then `2` to install and type `INSTALL`.

The desktop app keeps the backup in `~/ShinyRelay/backups` and reuses the first (stock)
backup on later installs. Copy that folder somewhere safe too.

## 5. During the install: what to expect

* About 15 minutes in all: Check under a minute, Back up about 9 minutes (or nothing, if
  you bring your backup files or skip it) (the Chromatic's
  serial link runs at 115200 baud), Install about 4 minutes. The page shows a progress bar,
  the step it is on and the time left.
* **Do not unplug the cable, switch the Chromatic off or press buttons until it says
  Done.** The page shows a banner while this matters.
* The screen goes dark and the Chromatic's USB devices disappear and come back several
  times (each time the console chip restarts). That is normal. Video capture in OBS or
  similar drops out during those moments.
* Each time the installer opens the Chromatic's serial port, the Wi-Fi chip restarts: an
  online game in progress drops for a few seconds.
* The installer stops on its own if a check fails. Before the first write nothing has
  changed. After a write it says what state the Chromatic is in and what to do.

## 6. Check that it worked

* The page says Done (the desktop app: DONE, MCU v0.17.10, FPGA 18.21).
* On the Chromatic: MENU > SYSTEM > FIRMWARE shows the same versions, and SYSTEM now has
  LINK CABLE, ONLINE, WI-FI and NETWORK.
* Your settings (brightness, palette, controls) are kept.

## 7. Set up Wi-Fi

**On the Chromatic (easiest):** press MENU, go to SYSTEM, open **WI-FI** and press A. Pick
your network from the list (bars show the signal, a lock means it has a password) and type
the password on the D-pad keyboard (aA# switches letters, capitals and symbols; SHOW shows
what you typed; OK joins). The result is in plain words: CONNECTED, WRONG PASSWORD, NETWORK
NOT FOUND and so on. The Chromatic remembers up to 5 networks and joins the strongest one in
range when the current one fails.

**With your phone:** SYSTEM > WI-FI > **SET UP WITH PHONE**. The Chromatic opens a temporary
Wi-Fi network called **ShinyRelay-XXXX** and shows its password on its own line, in capitals,
as three groups of five (like `ACE47-HJKLN-PRTX3`). Press A to show a QR code instead: scan it
with the phone's camera to join without typing. A setup page opens on the phone; pick your
home network and type its password there. A new password is made each time.

**From the installer (optional):** step 5 of the browser page, or the desktop app after the
install (`./shinyrelay.sh wifi`). The password goes to the Chromatic only; the installer
never saves it or writes it to its log.

2.4 GHz networks only.

## 8. The menus

Press MENU to open the on-screen menu, then go to the SYSTEM tab. The order is FIRMWARE,
PLAYER #, LINK CABLE, ONLINE, WI-FI, NETWORK.

### SYSTEM > LINK CABLE

What the link cable port does. Press A to change, LEFT/RIGHT to pick, A or B when done.

| MODE | Meaning |
|---|---|
| AUTO (default) | A Chromatic nearby (directly over the air, no router needed) or over the internet, whichever answers. |
| NEARBY | Only a Chromatic close by. |
| ONLINE | Only over the internet (pair in ONLINE first). |
| OFF | A normal link cable port. Uses the same power as stock. |

PARTNER: ANY pairs with the next Chromatic that answers; or pick one from the list of
Chromatics heard nearby. A "LINKED" message appears when two Chromatics find each other.

### SYSTEM > ONLINE

Your Shiny Gen account, for internet play and game rooms.

* NOT PAIRED: press A to pair.
* The screen shows a code. On a phone or computer, open **shinygen.ai/link**, sign in, and
  enter the code. Or press A to show a QR code and scan it. B cancels.
* PAIRED: the page shows `LINK <mode>` and your room. Press A for settings:

| Setting | Choices |
|---|---|
| ROOM | For classic link games online. APP (default): the room the Shiny Gen app picks for your account. MINE: meet your own other devices (no code). HOST: get a code to give a friend. JOIN: enter a friend's code. Shiny Gen GBC games use SYSTEM > NETWORK instead (section 10). |
| CODE | With JOIN: UP/DOWN picks each letter, LEFT/RIGHT moves, A finishes. |
| UNPAIR | Press A twice to remove this Chromatic from your account. |

(The VIA setting of earlier versions is gone: LINK CABLE's MODE now decides.)

### SYSTEM > WI-FI

Which network the Chromatic joins; see section 7.

### SYSTEM > NETWORK

The **game room** of a Shiny Gen GBC game (section 10). It shows the room status and the
players, and has HOST (shows the room code), JOIN CODE, MY DEVICES and LEAVE. When a Shiny
Gen game asks for a friend (for example MULTIPLAYER in Shiny Monsters Color), the Chromatic
opens this page by itself. "PAIR IN ONLINE FIRST" means: pair in SYSTEM > ONLINE.

### SYSTEM > GAME MODE and LANGUAGE (1.1.13 and newer)

* GAME MODE: play a game in Game Boy or Game Boy Color mode (AUTO is what the cartridge asks
  for), for the running game (THIS) or for every game (ALL), and LOGO shows the Game Boy boot
  logo when a game starts. A game that can run in both modes restarts when its mode changes.
  Needs console chip 18.34 or newer.
* LANGUAGE: ENGLISH or 日本語 (Japanese). Game titles and network names stay as they are.

## 9. Playing

### Two Chromatics nearby

1. Both Chromatics: Shiny Relay firmware, LINK CABLE on AUTO (or NEARBY). No Wi-Fi network
   is needed for this.
2. Wait for the LINKED message.
3. Start the link in both games the way you would with a cable (for example, the Cable
   Club in Pokemon, 2PLAYER in Tetris DX).

### Give a game to a Chromatic nearby (SHARE)

One Chromatic can send a game straight to another one next to it: your own games between your
two Chromatics, or the game a friend needs to play with you. No website, no Wi-Fi network and
no internet are needed. Your game stays where it was (it is copied).

1. On the Chromatic that gets the game: SYSTEM > DOWNLOAD, press B (FROM A CHROMATIC). It shows
   a 4-digit code.
2. On the Chromatic that has the game, pick the game and SHARE:
   - a game ON CHROMATIC: SYSTEM > PLAY, open the game, SHARE
   - a game on the card: SYSTEM > GAMES, open the game, SHARE
   - the cartridge: SYSTEM > GAMES, A, SHARE CART
3. Type the other Chromatic's code: UP and DOWN change a digit, LEFT and RIGHT move. After the
   last digit, WITH SAVE says whether the game's save goes too (NO unless you change it).
   Press A to SEND.
4. The other Chromatic shows who is sending which game, and asks where it should go:
   ON CHROMATIC (kept in the Chromatic), CARD (kept on its microSD card), or PLAY NOW (just play
   it, keep nothing). A place it cannot use is grey, with a word (FULL, KEPT, NONE, LOCKED,
   TOO BIG). Press A to TAKE IT, or B for NO.
5. Keep the two close until both say SENT / RECEIVED. If they get too far apart, both wait
   (OUT OF REACH, WAITING) and carry on when they are close again; after a minute apart they
   stop, and nothing half-sent is kept.

Every game is checked when it arrives: it only counts once every byte is exactly what the
other Chromatic has. A cartridge is read first, which takes about a minute (the screen goes
white for it, and nothing is written to the cartridge). To play together over NEARBY after a
share: the one that got the game plays it from where it went, the other plays its own copy
(for example its cartridge), then start the game's multiplayer as above.

### Over the internet

1. Both players set up Wi-Fi (section 7) and pair at shinygen.ai/link (SYSTEM > ONLINE).
2. One player sets ROOM to HOST and reads the code shown. The other sets ROOM to JOIN and
   enters it. Two Chromatics on one account can use MINE instead, with no code.
3. Start the link in the games.

Online play is new. Turn-based link play (trades, battles) works best online. Every byte goes
over the internet and back, so fast games slow down more online than nearby.

## 10. Games, and Shiny Gen GBC games with the app

### Classic link games

Tested so far: Tetris DX 2-player VS; Pokemon Gold and Silver trades both ways; Pokemon
Yellow trades; the link test ROM, 0 errors both ways. Other link games may work; we list a
game only after testing it.

Tips for Pokemon Gold, Silver and Crystal: at the Cable Club, both players should answer YES
within a few seconds of each other. If one player sees "link closed because of
inactivity", talk to the receptionist again on both sides. Remember that a trade moves the
monster: the sender no longer has it.

### Shiny Gen GBC games

Games made with Shiny Gen (https://shinygen.ai), such as Shiny Monsters Color, have
multiplayer built in for Shiny Relay. They do not use the link cable port: they talk to a
game room on the Shiny Relay server, and the other player can be another Chromatic **or the
Shiny Gen app** on a phone, tablet or computer playing the same game.

1. Set up Wi-Fi and pair (SYSTEM > ONLINE) once.
2. **With the Shiny Gen app (easiest):** sign in to the app with the account your Chromatic
   is paired to, open the same game and its multiplayer panel, host, and press **Invite my
   Chromatic** (the panel shows its status: off, online, joining, in the room). Press it
   BEFORE you start MULTIPLAYER on the Chromatic: the Chromatic then goes straight into that
   room. If MULTIPLAYER is already open on the Chromatic, it shows SYSTEM > NETWORK, the game
   room: pick **MY DEVICES** and it finds the same room.
3. **With a code:** in the game pick MULTIPLAYER; on SYSTEM > NETWORK one player picks HOST
   and reads the code, the other picks JOIN CODE and enters it. This works between two
   Chromatics, and between a Chromatic and the app (the app's Join with Code).

ROOM = APP: SYSTEM > ONLINE's ROOM setting (APP by default) is for classic link games
online. Shiny Gen games do not need it: Invite, MY DEVICES and codes work whatever it says.

Two Chromatics on the same account meet with MY DEVICES (or ROOM MINE), no code needed.

## 11. Power and battery

* Use the Power Core, 3 AA batteries of the same kind (alkaline or rechargeable; ModRetro
  notes that rechargeable AAs are not charged over USB), or USB power.
* Wi-Fi uses the most power while a link game is running. When the link is idle the Wi-Fi
  chip naps, then turns its radio off. A game that uses the link wakes it in about
  a second.
* If you do not play link games, set LINK CABLE to OFF. The Chromatic then uses about the
  same power as stock.
* For long link sessions, plug in USB power.
* Battery safety, as with any battery device: use only undamaged batteries, do not mix old
  and new or different kinds of AA cells, do not charge a damaged or swollen Power Core, and
  stop using the Chromatic if it gets unusually hot.

## 12. Updating the Shiny Relay firmware

Run the installer again (browser or desktop) when there is a new version. In the browser,
take a fresh backup of what is on it now in step 3 (that one is not a stock backup; your
stock backup from the first install does not fit the firmware it has now), or skip it.
Keep your original stock backup from the first install.

ModRetro's updater (MR Updater) says a Chromatic with Shiny Relay is "up to date",
because our version numbers are higher than ModRetro's. Its **Update anyway** replaces
Shiny Relay with official firmware (section 13).

## 13. Going back to stock

* **Browser:** on the installer page, open **Put my old firmware back**, choose your three
  backup files and click **Restore**. It checks that the backup belongs to this
  Chromatic, writes both chips, and reads them back.
* **Desktop app:** choose `5` (restore).
* **No backup, or you want ModRetro's newest firmware?** Use ModRetro's Chromatic Firmware
  Updater (MR Updater,
  https://support.modretro.com/en_us/articles/chromatic-firmware-updater-ryhoYnzCx). It
  says the Chromatic is "up to date" (our version numbers are higher): click **Update
  anyway**. That installed ModRetro's firmware (0.13.8) on both chips of our test
  Chromatic. Your backup is still the only way back to the exact firmware you had.
* **ModRetro's Cart Clinic** needs ModRetro's firmware: go back to stock first (either way
  above), then Cart Clinic works.

Restoring removes your Wi-Fi settings and pairing from the Chromatic.

## 14. If something goes wrong

The installer stops by itself on any problem and says what state the Chromatic is in.

* **It stopped before writing:** nothing changed. Fix what it says (power switch, cable,
  one Chromatic only) and run Check again.
* **The FPGA write failed or the new FPGA did not start:** the installer puts the previous
  FPGA image back automatically and stops before the ESP32.
* **The Chromatic's serial port no longer appears** (the screen stays dark, the browser
  cannot find "Chromatic - Player 01"): use **Rescue** under "Put my old firmware back" in the browser (or
  `./shinyrelay.sh rescue-fpga --backup <folder>`) with your backup files. It needs only the
  GWU2X bridge, which works even when the FPGA image is broken. No backup: **Rescue
  without a backup** puts the installer's own console chip firmware on instead (not your
  old one); then run Install again.
* **You skipped the backup and a write failed:** there is no old firmware to go back to;
  the page writes the new firmware again (once by itself). Click Install again, or use
  Rescue without a backup as above.
* **"Two Chromatics are connected":** unplug the other Chromatic, reload the page and
  connect again. Nothing was written.
* **The ESP32 write failed:** the ESP32's boot ROM cannot be overwritten, so this is always
  recoverable. Run Install again or Restore.
* **The Chromatic seems stuck:** unplug USB, take the batteries or Power Core out, wait
  2 minutes, put them back and switch on. Try another USB port or cable.
* **Nothing works:** try ModRetro's Chromatic Firmware Updater (MR Updater, click Update anyway), which installs official firmware, and
  contact us with the installer log.

## 15. Troubleshooting

| Problem | Try this |
|---|---|
| The browser lists no device when you click Connect | Use a data cable, switch the Chromatic ON, try another USB port. On Windows, install the WinUSB driver for GWU2X (section 3). On Linux, add the udev rule. |
| "Another program is using the Chromatic" | Close the ModRetro Update Tool, Gowin Programmer, serial monitors and other tabs of the installer page; unplug and replug. |
| "The Chromatic is not switched on" | Switch the Chromatic ON. If the battery is flat, charge it or use USB power with the switch ON. |
| "This does not look like a Chromatic we have tested" | Your Chromatic has a different part than the ones we tested. Do not force it; contact us with the log. |
| "Chrome needs one more click" / "Nothing was picked in the list" | Click Connect again and pick the highlighted name. |
| "Your Chromatic was unplugged or restarted" | Click Reconnect and pick both devices again. Chrome sees a replugged Chromatic as a new device. |
| NO NETWORK / WRONG PASSWORD | Set up Wi-Fi again (section 7). Use a 2.4 GHz network. Move closer to the router. |
| No LINKED message nearby | Both on LINK CABLE AUTO or NEARBY, close to each other? Or play online. |
| The game says the link failed | Move both players closer to the router and try again. Busy Wi-Fi causes short stalls. |
| A trade or battle stops at "Please wait" | Back out on both sides and enter the Cable Club again. |
| PAIRING FAILED | Check that Wi-Fi works (SYSTEM > WI-FI shows CONNECTED), then press A to try again. |
| NO SUCH CODE | The code is wrong or the host left. Ask the host for the code again. |
| THE ROOM IS FULL | Two players are already in that room. |
| PAIR IN ONLINE FIRST | Pair in SYSTEM > ONLINE, then open NETWORK again. |
| The firmware page shows the old version after an install | Switch the Chromatic off and on. If it still shows the old version, run Check and send us the log (Save log). |

## 16. Known issues

| Status | Issue | What to do |
|---|---|---|
| Known | Pokemon Gen 2 Cable Club is sensitive to timing on busy Wi-Fi. | Answer YES on both sides within a few seconds; stay near the router. |
| Known | Fast real-time link games run slower than over a cable. | Turn-based link play works best. |
| Testing | Chromatic to Chromatic, and online play. | Tell us how it goes. |
| Known | The first link byte after the Wi-Fi chip has been asleep takes about a second. | Normal; games wait for it. |
| Known | Opening the installer page's serial connection restarts the Wi-Fi chip. | An online game drops for a few seconds; it reconnects. |
| Known | The desktop app does not run on Windows yet. | Use the browser installer. |

## 17. Privacy

* The installer page runs in your browser. It does not upload your firmware, backups or
  Wi-Fi settings anywhere.
* Your Wi-Fi password is stored on the Chromatic only (in its settings memory). Your backup
  files contain a copy of that memory, so keep them private.
* Online play: when you pair, your Chromatic gets a device token for your Shiny Gen account.
  During online play the link bytes go through the Shiny Relay server (or directly between
  the two Chromatics when your routers allow it). Unpair from SYSTEM > ONLINE at any time.

## 18. Safety, warranty and your risk

* Installing custom firmware is at your own risk. The installer checks every chip ID, backs
  up both chips first and verifies every write, but no tool can rule out every failure.
* You do not need to open the Chromatic. Shiny Relay is a firmware install over USB.
* ModRetro's warranty excludes damage from unauthorized modification. Restore the stock
  firmware (section 13) before sending a Chromatic for warranty service.
* The Wi-Fi radio is the one already built into the Chromatic. Shiny Relay uses it through
  Espressif's standard Wi-Fi driver.
* Shiny Relay firmware: Modified by Shiny Gen. Not affiliated with or endorsed by ModRetro or Nintendo.

## 19. Help and changes

* Questions and problems: https://shinyrelay.com. Include the installer log (Save log in the
  browser, or the `session.log` path the desktop app prints). Logs never contain your Wi-Fi
  password.
* What changed in each version: `CHANGES.md` in the source release.
