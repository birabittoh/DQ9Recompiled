# Companion app

The game can show your progress and where you are on a web app on your phone.
It is built on the `recomp-companion` client (`ext/recomp-companion`), linked
into the runner with `-DNDS_COMPANION=ON` (`scripts/build.py` turns it on when
the submodule is there). The pages and the data they show are in the
DQ9Recompiled-Companion repository.

Nothing is sent until you pair.

## Pairing

Options, General, "Pair with the companion app". The game asks the server for
a code and shows its link as a QR code over the game: scan it with your phone
and sign in there. Pressing the row again pairs from this device's own browser
instead (and takes the code away). On Android the browser opens by itself. The
code shows for at most five minutes. Once paired the row reads "Unpair
(<account>)"; unpairing takes a second press.

## Settings

`[companion]` in `game.toml`, overridable in the player's `settings.toml`:

| Key | Default | Meaning |
|---|---|---|
| `server_url` | `https://companion.birabittoh.duckdns.org/games/dq9` | The app's address. `http://localhost:8799/games/dq9` for a local server (`scripts/serve_local.sh` in the Companion repo). |
| `game_id` | `dq9` | The game's id on the server. |
| `enabled` | `true` | `false` keeps the client from starting. |

## Files

`<data folder>/companion/`: `companion.json` (device token, last acknowledged
state), `spool/`, `catalogue.json`. Delete `companion.json` to forget the
pairing.

## What is sent

* The save slot you play, as the game keeps it (28644 bytes from the slot's
  start, blob `save`, and after them the counts of the monsters the game adds
  to the list), when the game starts and each time you save. The app
  reads everything else from it: characters, bag, bestiary, quests, recipes,
  accolades, records, maps.
* While you play, the same blob kept up to date from memory once a second:
  bag, key items, gold, story flags, gathering spots, bestiary, alchemy,
  accolades and battle records, canvassed guests and a few more sections the
  game saves as they are. The party's characters, quests and treasure maps
  change only when you save.
* The monsters a mod adds to the Defeated Monster List (`monsters`, once):
  their names, descriptions, statistics, moves and items. The app knows only
  the original game's by itself. Only a hash goes out at first. The server asks
  for the rest if its owner approved exactly this data and no other game has sent
  it yet, keeps it in memory and never stores it; your browser keeps the last
  copy for when the game is closed. Data that is not approved stays here, as
  `companion/relay_monsters.bin`, and the log says so: the server's owner needs
  that file to approve it.
* In battle, twice a second (blob `battle`, removed when it ends): each
  fighter's HP, MP, their maximums and status bits, with the monsters'
  species and letters. The app's Characters page shows the enemies and the
  party's statuses from it.
* In a grotto (blob `grotto`, removed when you leave it): the 28 bytes the save
  has for its treasure map. The app's page of that grotto shows you on its
  floors with them. After them, the time at which the clock that decides what
  chests hold was at 0 (in the server's time, so the two devices' own clocks
  don't matter), for the app's chest timer and, only while the "Chest
  contents" setting is on, what each chest of your floor holds and whether you
  opened it.
* The console's MAC (blob `mac`, the one the game sends to Nintendo WFC), for
  the DQVC calendar's daily stock.
* The day, the first time a save is loaded on it (the party on a field map
  for 3 seconds after the title): goal `played`, with your local day number.
  The server keeps one per day and asks the game for a screenshot of it,
  that day's reward; it shows on the timeline. Your other goals are read from the save
  on the server, which asks for a screenshot of each in the same way.
* Screenshots of the game as the window shows it, at its size there: Print
  Screen, a press of the left stick or the touch button takes one (and saves it on the device
  as PNGs, paired or not), and the app can ask for one. The world goes up as a JPEG
  and everything drawn over it as a separate transparent PNG: menus and text
  (the 2D in front of the 3D, and the message windows, battle text and HUD
  the game draws with the 3D engine in screen space, told apart by their
  orthographic projection), the bottom screen shown over the top one, the UI
  drawn at the "UI size" setting, and the runner's own overlays. The app
  can show the shot with or without them.
* Where you are, about ten times a second while the app's map is open (else
  with the regular sync): the map id, the party leader's x and z in world
  units and their facing in radians.
* The game version, the platform (`win-amd64`, `android-arm64`, ...) and a
  device name (the host name).

## Implementation

The runner owns the client (`ext/ndsrecomp/runner/src/companion.cpp`): start
and stop, the Options row (`companion.account`), the QR code (drawn like the
close prompt) and, on Android, an HTTPS transport over the updater's client.
`src/hooks/companion.cpp` reports the game's state: the save through the
runner's save observer (`title_save.h`), the location from the frontend
thread's per frame tick (`nds_companion_set_tick`), with the addresses in its
header comment.
