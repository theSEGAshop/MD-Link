# MD-Link ROM Patcher

A single HTML page that patches Sega Mega Drive ROMs entirely in the browser.
Open `index.html` from a local web server or from GitHub Pages. No build step
and no outside libraries are required.

The ROM never leaves the computer. The page fetches `games.json`, recipes and
adapter firmware from the same site. Finding a player and updating an adapter over
Wi-Fi use a public message server, only when you press their buttons.

## Use

1. Open the page. Search the games list or filter by status. Pick a game to
   see which versions work.
2. Drop in a ROM: `.bin`, `.md`, `.gen`, or `.smd`. You do not have to pick a
   game first.
3. The page converts `.smd` files, works out the SHA-1, finds that dump in
   `games.json`, and fetches only that recipe.
4. It checks the ROM against the recipe SHA-256, then patches and downloads a
   new file if every expected byte matches.

### Folders

In Chrome or Edge, **Your folders** lets you choose the folder your games are in and the folder patched games go to. The
page looks inside subfolders too, lists the games it knows, and patches each with one click. It remembers both folders; the
browser may ask you to confirm them when you come back. Originals are only read. Other browsers can read a chosen folder but
can't remember it, and save to Downloads.

**Download this patcher** saves the offline copy, one file with every patch built in.

### Lonely mode

The second tab gives a game a computer player 2, for one console and no adapter. It has its own list, `lonely.json` (the same
format as `games.json`), its own recipes (`recipes/lonely-*.json`) and its own two folders. Saved files end in ` - Lonely.bin`.
Without `lonely.json` the tabs stay hidden.

### Adapters

**Your adapters** makes the Pico's file with your Wi-Fi settings, writes it over USB, and updates a Pico 2 W over Wi-Fi. It is the
adapter part of the Neo-Pool MD Link page, with the same file format and storage names. The firmware is in `adapter/`:
`npl_adapter.uf2` (Pico 2 W, two-slot layout), `npl_adapter_picow.uf2` (Pico W) and `md-link-test.bin` (the lead tester). They hold
no Wi-Fi settings.

Patched games find each other on the same network without a message server.

### Internet play

**Play over the internet** has a lobby (its own, apart from Neo-Pool's) and Neo-Pool's secure pairing. The page gives the pairing
to the adapter. Firmware 05 and later then finds its outside address with STUN (`stun.l.google.com`, `stun.cloudflare.com`), swaps it
with the other adapter encrypted with the pairing's key, and the two talk directly by UDP, every message signed. If either
router won't allow it, the page says so; there is no relay. Nothing goes online until "Go online" is pressed.

Status values:

- **Ready** — the patch works on real consoles.
- **Testing** — a recipe exists, but it has not been proven on real consoles
  yet. The page warns you and still allows the patch.
- **Wanted** — the dump is known, but there is no recipe yet.

If the SHA-256 does not match the recipe, the page reports that the version is
not supported and does not guess. If any expected byte is wrong, the patch
stops and nothing is saved.

**Advanced** still lets you load your own recipe file.

## Recipe format

See the documentation in `index.html`. A recipe needs:

- `gameName`
- `romSize`
- `sha256`
- `outputSize`
- `changes`: `{ address, expected, newBytes }`
- `codeBlocks`: `{ address, bytes }`, plus `expected` if the block lands inside the original game

Overlapping edits, unknown fields, empty recipes and other format versions are
refused. Do not change the recipe format.

Addresses are offsets in the converted ROM. `.smd` files are de-interleaved
before hashing or patching.

## How to add a game

1. Add the game and its versions to `games.json`. Give each game a unique
   `id`, and each dump a unique SHA-1 and its plain-ROM `size` in bytes.
2. Leave a version as `"status": "wanted"` until a recipe exists. Do not mark
   a version `"ready"` until it has been proven on real consoles.
3. When a recipe is ready, save it as `recipes/<name>.json` and set
   `"status": "testing"` (or `"ready"` after hardware testing), plus
   `"recipe": "recipes/<name>.json"`. The recipe `romSize` must match the
   version `size`.
Recipe paths must look like `recipes/<name>.json`. The page refuses any other
path.

## Hosting

Host the folder on GitHub Pages. Relative paths are used throughout, so a
project subfolder is fine. Serve `index.html`, `games.json` and `recipes/`.
