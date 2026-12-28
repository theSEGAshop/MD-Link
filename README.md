# MD-Link - the Mega Drive / Master System link adapter (TSS Studios)

A Raspberry Pi **Pico 2 W** (or original **Pico W**) in the console's **port 2** that puts the console on the
internet. One adapter and one firmware for every game that uses it: the firmware notices which game is talking
to it and switches by itself.

| Game | What the adapter does | Repository |
|---|---|---|
| Neo-Pool MD (Mega Drive) | LINK PLAY over the internet: the adapter plays the other console's part of the link cable | [Neo-Pool-MD](https://github.com/theSEGAshop/Neo-Pool-MD) |
| Neo-Pool SMS (Master System) | PLAY ONLINE (`npsm.c`) | [Neo-Pool-MS](https://github.com/theSEGAshop/Neo-Pool-MS) |
| MDMC - Mega Drive Media Centre | internet radio (Shoutcast/Icecast) and RSS feeds (`radio/`) | [MDMC](https://github.com/theSEGAshop/MDMC) |
| MSMC - Master System Media Centre | internet radio (`radio/`) | [MSMC](https://github.com/theSEGAshop/MSMC) |
| Your own Mega Drive games | two consoles in one game, at home or over the internet: patched by the [MD-Link ROM Patcher](https://thesegashop.github.io/MD-Link/) (`lsn.c`, `p2p.c`) | [patcher/](patcher) |

**This is the only place the adapter's code lives.** Every game above takes its firmware and adapter code from
here when it builds; change the adapter here, never in a game's repository.

## Getting the adapter file

Make it in a game's link page, which puts your Wi-Fi settings into the firmware (in your browser; nothing is
sent anywhere): [Neo-Pool MD Link](https://thesegashop.github.io/Neo-Pool-MD/) or
[Neo-Pool MS Link](https://thesegashop.github.io/Neo-Pool-MS/). Both serve the newest firmware from this
repository, and the same file works for every game. The settings-free firmware is in `firmware/`:
`npl_adapter.uf2` (Pico 2 W, with the two-slot layout for Wi-Fi updates) and `npl_adapter_picow.uf2` (Pico W).

## What's in here

| | |
|---|---|
| `pico/` | the firmware: core 1 runs the console port without a pause, core 0 Wi-Fi and the message server; `config.h` the settings block in flash; `ab_layout.json` and `make_ab_uf2.py` the Pico 2 W's two-slot layout and its file |
| `bridge.c/.h` | Neo-Pool MD's LINK PLAY: watches the console's lines for its role, connects to it (in the opposite role) only while both consoles are on their link screen and the other adapter is there, passes packets both ways |
| `link/link.c/.h` | the Mega Drive game's link protocol, the same file as each Mega Drive game's own `src/link.c` |
| `chan.c/.h` | numbered, acknowledged packets between the two adapters, so a lost or repeated message on the server doesn't matter |
| `npsm.c/.h`, `npsm_proto.h` | Neo-Pool SMS's online play (the console side is the game's `sms/net_sms.c`) |
| `radio/` | MDMC and MSMC: the stations, the MP3 decoder, the RSS feeds, and their link (`mdmc_proto.h`) |
| `npl_sec.c/.h` | the security: SHA-256 and HMAC, the page's sealed control messages, the adapter's answer, signed room messages |
| `npl_ota.c/.h` | firmware updates over Wi-Fi, the adapter's side |
| `firmware/` | the built firmware, kept current by GitHub on every push to main |
| `linetest.c/.h` | LINE TEST: answers the console on each of the six wires by itself |
| `testrom/` | MD-Link Adapter Test Software, a Mega Drive ROM (`md-link-test.bin`); see Testing an adapter |
| `tests/` | `sec_check.c` and `ota_check.c`, the adapter's own tests (`selftest`) |
| `tools/install.sh` | copies the adapter's code into a game's folder for its builds (below) |
| `wiring/` | the wiring diagram |

## Parts (per adapter)

- Raspberry Pi **Pico 2 W**, or the original **Pico W** (the Wi-Fi ones; a plain Pico or Pico 2 won't do).
  Choose which under "Your Pico" in the page: each has its own firmware. The wiring is the same.
- a **bidirectional level shifter**, BSS138 type, 6 channels (an 8-channel board, or two 4-channel ones)
- a **DB9 female** plug for the console's port 2 (or the plug end of an old Mega Drive pad cable)
- a USB lead and a phone charger to power the Pico
- optional: an LED (a diffused one looks best) and a 220-330 ohm resistor, for a light that fades (below)

## Wiring

**Wiring diagram:** a print-quality pinout of the Pico 2 W, the level shifter and both views of the DB9 (console port and the end of your extension lead), so the plug isn't read backwards:

![Neo-Pool-MD Link Adapter wiring](wiring/npl_adapter_wiring.svg)

[SVG](wiring/npl_adapter_wiring.svg) · a 2400px PNG is produced by [`wiring/build_diagram.py`](wiring/build_diagram.py)

```
console port 2 (DB9)          level shifter            Pico 2 W
pin 1  D0  ------------------ HV1 | LV1 ------------- GP2  (pin 4)
pin 2  D1  ------------------ HV2 | LV2 ------------- GP3  (pin 5)
pin 3  D2  ------------------ HV3 | LV3 ------------- GP4  (pin 6)
pin 4  D3  ------------------ HV4 | LV4 ------------- GP5  (pin 7)
pin 9  TR  ------------------ HV5 | LV5 ------------- GP6  (pin 9)    the console's strobe, read
pin 7  TH  ------------------ HV6 | LV6 ------------- GP7  (pin 10)   our strobe
pin 5  +5V ------------------ HV  (the shifter's 5 V side, reference only)
                              LV  ------------------- 3V3(OUT) (pin 36)
pin 8  GND ------------------ GND ------------------- GND  (pin 3 or 8)
pin 6  TL  not connected (leave it unwired at both ends)
                                          optional LED: GP8 (pin 11) -- resistor -- LED -- GND
```

- **Six signal lines only:** D0-D3, TR and TH. TL (pin 6) is not used by this adapter; TR is the
  console's strobe (the Pico reads it), TH is the adapter's strobe (the Pico pulls it). Neither is a clock.
  The pins are fixed in `pico/main.c` (`PIN_D0` 2, `PIN_PEER` 6, `PIN_OURS` 7). Spare shifter channels
  stay unconnected.
- **Power the Pico from USB only.** Never join the console's +5V to the Pico's VBUS or VSYS, not even
  through a diode: two supplies must not feed each other, and the Pico W's Wi-Fi draws more than the
  controller port is meant to give. The console's +5V goes to the shifter's HV pin and nowhere else.
- Don't leave the Pico powered on USB for long with the console switched off: the shifter can leak a
  little 3.3 V back into the unpowered console's I/O chip.
- **Port 2 only.** The game's link code uses port 2 ($A10005 / $A1000B), where the link cable goes. Wiring
  to the Model 1 internal EXT port would need game changes and isn't supported.
- Like the consoles, the adapter only ever pulls a line low or lets it go; it never drives one high.
  The level shifter keeps the console's 5 V off the Pico's 3.3 V pins.
- The adapter does not answer the TH select line, so the game's pad check sees it as a link partner, and
  the pad code at power-on sees an empty port.
- Plug it into the console with the console switched off.

## Updating the firmware

### Over Wi-Fi (Pico 2 W)

In the page, step 1, open **Update the adapter over Wi-Fi** and press **Update over Wi-Fi**. The page sends the
firmware next to it to your adapter through the message server (a few hundred KB, in signed 1 KB pieces), so
the adapter can stay plugged into the Mega Drive. It takes a minute or so; keep the page open. The adapter's
light flickers quickly while the pieces arrive.

How it stays safe:

- **Two copies.** The Pico 2 W's flash holds two copies of the firmware, slot A and slot B (1.5 MB each; the
  settings stay in the last 4 KB, as before). The adapter runs from one and the update goes into the other,
  so the copy that works is never touched.
- **Only your page.** Every piece is signed with the adapter's own key, which only the page that made its file
  knows. A page with another adapter code is refused ("doesn't recognise this page's adapter code").
  Each update has its own random number from the adapter, so nothing recorded from an earlier one can be played back.
- **Checked before it's used.** The first 4 KB (where the Pico's boot ROM finds firmware) is held back and
  written last, only after the whole image's SHA-256 matches the one the page signed. A copy cut off half way
  never looks like firmware.
- **On approval.** The Pico restarts into the new copy *on trial* (the RP2350 boot ROM's "try before you buy").
  The new copy keeps itself only once it's back on Wi-Fi and the message server, within 2 minutes; the page then
  says **Updated**. If it can't get there, or it hangs (the boot ROM's watchdog), the Pico goes back to the old
  copy by itself, and the page says it **went back to its old firmware**. Unplugging it during the trial does
  the same.
- **Not while linked.** The adapter refuses an update while it's paired, or while its Mega Drive is on the
  LINK PLAY screen, so a game is never cut off.

The original Pico W has no room for two copies and is updated over USB only.

**The first time:** an adapter set up before Wi-Fi updates has one copy at the start of its flash and no
slots. Make its file again and put it on over USB once (below). That file carries the slot layout (a partition
table) as well as the firmware and your settings, so it's still one drag. From then on, updates can come over
Wi-Fi; a USB update still works any time (it puts the firmware in slot A).

The USB serial log shows it all: `UPDATE: running from slot A; updates over Wi-Fi go into slot B`, progress
while the pieces arrive, `TRIAL: on the message server: approved` after the restart, or
`UPDATE: the last update didn't approve itself` if it went back.

### Over USB

Make a new adapter file in the page (the newest firmware goes into it), then put it on the Pico. The easy way,
in Chrome or Edge with the Pico plugged into the PC: press **Write it to the Pico**. The page restarts the Pico
as its USB drive by itself (it asks for the Pico's port the first time and remembers it), then press the button
again and choose the drive (RP2350, or RPI-RP2 on a Pico W). It won't restart the adapter while you're paired.
A brand-new Pico, without the adapter firmware yet, needs its BOOTSEL button held while you plug it in.

Without the page's button, put the Pico in its USB-drive mode and drag the file on. Any of these gets it there:

- type `BOOTSEL` and Enter in a serial terminal on the Pico's COM port (115200; PuTTY, the Arduino IDE's
  serial monitor...). The power-on line `FIRMWARE: ... build ...` says which firmware it has.
- open the Pico's COM port at 1200 baud: `mode COM5: BAUD=1200` in a Command Prompt (the Pico's COM number
  from Device Manager). Close any other program that has the port open first, or Windows refuses.
- `picotool load -f npl_adapter_<id>.uf2` (Raspberry Pi's picotool): restarts it, copies the file and starts it
- hold BOOTSEL while plugging it in.

It's safe with the console on, but not in the middle of a LINK PLAY game (the link drops).

## LED

The Pico's own LED blinks; the optional LED on GP8 shows the same states, but the good ones fade in and
out, so it's obvious at a glance that everything is running smoothly. (The Pico's own LED is on the Wi-Fi
chip and can only be on or off; GP8 is a PWM pin.)

| Pico's LED | GP8 LED | |
|---|---|---|
| off | off | no Wi-Fi (yet) |
| slow blink | slow blink | reaching the message server |
| a blink every 2 seconds | a slow breath (4 s) | ready, not paired: pair it in the browser page |
| a blink a second | a quicker breath (2 s) | paired, waiting for the other player's adapter |
| double blink | two soft pulses | both adapters there: waiting for the consoles (LINK PLAY, one HOST, one JOIN) |
| triple blink | triple blink | both consoles are HOST (or both JOIN): set one to the other on the LINK PLAY screen |
| on | a steady breath, never fully off | linked |
| - | three quick fades | the secure pairing has reached this adapter ("secured") |
| fast flicker | fast flicker | no settings, or settings from before secure pairing: make its file in the browser page |
| quick flicker (5 a second) | quick breaths | taking a firmware update over Wi-Fi |

The USB serial port (115200) logs every stage: Wi-Fi, the message server (`MQTT CONNECT STATUS: 0`), the room
(`ROOM: in ..., messages signed`; `ROOM: dropped a message ...` if anything unsigned turns up), then once a second while something changes a `CONSOLE ...` line: this console's lines and role,
the other adapter and its console, whether this adapter is connected to its console (`armed`, link `BEACON` ->
`READY` -> `QUIET` -> `RUN`), frames checked good/bad and the link packets sent to / received from the other
adapter, with a `HINT:` when it is stuck.

## Testing an adapter

`testrom/md-link-test.bin` is MD-Link Adapter Test Software, a Mega Drive ROM with its own version number. The link
page has it to download. Put it on a flash cart and plug the adapter into port 2:

- LINE TEST tries the six wires one at a time and says which is broken, loose, swapped, stuck low or touching another,
  with its hole, level shifter pin and Pico pin. The plug is drawn looking into the holes. UP / DOWN keeps testing one
  wire, with a tick for each contact, so the lead can be bent along its length to find a break.
- LINK TEST and STRESS TEST need two consoles, one HOST and one JOIN, over two adapters or a link cable.
- OSCILLOSCOPE draws the wires live, as high or low (it can't measure volts).
- LAST REPORT says what the last link or stress test found.

LINE TEST needs the adapter's `linetest.c` (firmware from 27 December 2026 on). With older firmware every wire says NO
ANSWER. How it works: the console pulls one line low twice for about 33 ms, and the adapter answers on the same line,
for 60 ms x (line number + 1), so a swapped wire gives itself away by the length of its answer.

To build it: SGDK 2.11, then `GDK=/path/to/sgdk sh testrom/build.sh`.

## The browser page

Open `neopool_link.html` (online it's on the project's GitHub Pages; see below) in Chrome, Edge or Firefox.
First pick how you play: **Mega Drive** (with a Pico adapter) or **This browser** (the game runs in the
page; nothing to set up, so step 1 is only your name).

1. **Your adapter** (once): your name, your Pico (Pico 2 W or Pico W), Wi-Fi name and password, then "Make
   my adapter file". It saves `npl_adapter_<id>.uf2`. Hold the Pico's BOOTSEL button while you plug it into
   the PC; it opens as a drive called RP2350 (Pico 2 W) or RPI-RP2 (Pico W). Drag the file onto it, or use
   "Write it to the Pico" (Chrome and Edge). The Wi-Fi password goes into that file only: the page doesn't
   keep it or send it anywhere. The file also holds the adapter's own secret key (the page keeps a copy).
2. **Find a player**: everyone with the page open is a ball on the table. Click one to challenge them; they
   get "ACE wants a game". When they say yes, the two pages set up a secure pairing by themselves, each
   hands its adapter the pairing's key, and the LEDs move on. The page shows **Pairing secure** once your
   adapter confirms. Then on both Mega Drives: Options > LINK PLAY, one HOST and one JOIN.

The pairing stays until either player presses "End the pairing", so the page can be closed during play.
The Wi-Fi country (under More settings; it defaults from your browser's language, "Other / worldwide" if unknown) sets which
channels the adapter may use: a router on channel 12 or 13 needs the right country (UK: United Kingdom). It is stored in the
adapter file; adapter files made before this option existed simply use worldwide.

Wi-Fi security (also under More settings): **Automatic** asks for WPA2 or WPA3, whichever the router offers,
and tries WPA2 only if that fails; WPA2 only and WPA3 only are there for fussy routers. Either way a player
on WPA2 can play one on WPA3: it only covers the hop from each Pico to its own router.

The adapter code (under More settings) is the adapter's ID and its secret key, which tie the page to your
adapter; to use another computer, copy the whole code into the same box there (keep it to yourself). The
page needs `npl_adapter.uf2` (or `npl_adapter_picow.uf2`) next to it; opened from a file on your PC, choose
the firmware under More settings. Open the page over https (GitHub Pages) or from `localhost`: browsers only
allow the key exchange there.

**Security:** names, challenges and the lobby pass through a free public server where anyone could read
them, so use a name you're happy to share. Game messages can be seen there too, but nobody else can join a
pairing, send a move or change one: see "Secure pairing" below. Wi-Fi details never leave your adapter.

## Secure pairing

All automatic; the formats are in `npl_sec.h`.

1. **Keys.** Each browser makes one key pair (ECDH, P-256) of its own and keeps it. Each adapter has its own
   16-byte secret key, made by the page with the adapter file and kept in the file and the page.
2. **The exchange.** The challenge carries a *commitment* (a hash of the challenger's public key), the answer
   carries the other player's public key, then the challenger reveals its key and the other page checks it
   against the commitment. Both pages then work out the same shared secret, and from it the pairing's room
   key and a short check code (e.g. `CUE 7 RACK`). The commitment means a server in the middle can't pick
   keys that make the two players' codes come out the same.
3. **To the adapter.** Each page sends its own adapter the room and the room key in a control message sealed
   with that adapter's key (`adapter/<id>/room`). The adapter answers on `adapter/<id>/ack`, signed with its
   key: the page shows **Pairing secure**.
4. **In the room.** Every message between the adapters carries a tag made with the room key; anything else
   is dropped as if the server had lost it. The rewards sender and the browser adapter do the same.
5. **Someone in the middle.** Anyone on the public server can send messages claiming to be a player, but they
   can't stop the real ones arriving. So two different keys or rooms for one pairing mean someone is trying
   to sit in the middle: the page cancels the pairing and says so (and won't accept a challenge that came
   twice in different forms). Each page also remembers the keys of players it has paired with, and warns if
   one has changed since the last game (normal after a new computer or browser).
6. **The extra check.** Under the badge, "Verify with your opponent" shows the check code: read it out to
   each other. If the codes match, nobody is in the middle, not even the company running the server.

What it doesn't cover: the server can still see who plays whom, and could stop delivering messages
(the game is then lost on both consoles, as with any dropped connection). A replayed old message can at
worst reset the current link, not inject a move.

## How it fits together

```
console A --port 2-- adapter A ==Wi-Fi== public MQTT server ==Wi-Fi== adapter B --port 2-- console B
                                              ||
                           browser page (player A)   browser page (player B)
```

- The adapters mirror their consoles: an adapter connects to its console only while the other adapter is
  in the room, both consoles are on their link screen, and one is HOST and the other JOIN. When a console
  goes away, or the internet connection drops, both adapters let go: the consoles see the link lost (in a
  game: not counted; in the lobby: back to waiting).
- Packets the other console sends before this one has connected (its HELLO and the host's setup) are kept
  by the adapter and passed on once it has.
- Server topics, all under `neopoolmd/v1/`:
  - `lobby/<player>`: a player's presence (retained; the page's last will clears it)
  - `inbox/<player>`: challenges and answers between pages
  - `adapter/<id>/status`: `1` while an adapter is connected, `0` when it isn't (retained, last will)
  - `adapter/<id>/room`: the room the page paired the adapter into and its room key, sealed with the
    adapter's key (retained; a sealed empty room for none)
  - `adapter/<id>/ack`: the adapter's signed answer once it's in that room (retained)
  - `room/<room>/<id>`: what an adapter sends the other, signed; each listens to `room/<room>/+`
- Adapter messages (`chan.c`): `[1][epoch]` then `S role present`, `R seq ack data` (one link packet) or
  `A ack`. Up to 16 unacknowledged, resent after 0.7 s; the other adapter counts as gone after 9 s of quiet.
- A browser player's adapter is the page itself: it publishes the same `adapter/<id>/status`,
  `adapter/<id>/ack` and `room/<room>/<id>` topics as a Pico, with the same security, so the other side
  can't tell the difference.
- Servers: EMQX `broker.emqx.io` (the default) or HiveMQ `broker.hivemq.com`, chosen under More settings.
  Both players must use the same one; changing it means making the adapter file again.


## Building

GitHub does it (`.github/workflows/firmware.yml`): every push builds `npl_adapter.uf2` and
`npl_adapter_picow.uf2` (the run's artifact), runs the tests, and on `main` commits both to `firmware/`.
A tag `v1`, `v2`... also makes a release. By hand, with the Pico SDK 2.1.1 and an Arm compiler:
`cmake -S pico -B build -DPICO_BOARD=pico2_w && cmake --build build` (or `-B build-picow -DPICO_BOARD=pico_w`
for the Pico W). The Pico 2 W build also makes `npl_adapter_ab.uf2`, the file with the two-slot layout (it needs Python 3).

## Using MD-Link in a game

A game's workflow fetches this repository and copies the code where its builds expect it:

    git clone --depth 1 https://github.com/theSEGAshop/MD-Link "$RUNNER_TEMP/md-link"
    sh "$RUNNER_TEMP/md-link/tools/install.sh" adapter        # bridge.c, chan.c, npsm.c, link/, radio/, pico/...

and takes the firmware for its page from `firmware/`. The copied files are ignored by the game's `.gitignore`,
so they never get committed there again.

## Tests (on a PC)

- `tests/sec_check.c` - `sec_check selftest`: SHA-256 and HMAC known answers, sealing, signing, tampering.
- `tests/ota_check.c` - `ota_check selftest`: firmware updates on a pretend flash slot: a whole update, pieces
  out of order or changed, replays from an earlier session, a cancel, the wrong SHA-256, not firmware, firmware
  for another chip, refusals (paired or linked, no slots, a Pico W, too big), a stall, a flash write failing.
- The games test the adapter with themselves: Neo-Pool MD's `tests/adapter_test.c` (two consoles through two
  simulated adapters), its page and emulator tests, and Neo-Pool SMS's `site/tests/`.

    cc -O2 -Wall -I. -o tests/sec_check tests/sec_check.c npl_sec.c && tests/sec_check selftest
    cc -O2 -Wall -I. -o tests/ota_check tests/ota_check.c npl_ota.c npl_sec.c && tests/ota_check selftest
