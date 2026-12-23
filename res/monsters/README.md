# Monsters added to the Defeated Monster List

One `.toml` per monster. The build puts them in the game's list
(`src/hooks/extra_monsters.cpp`): a new one is a new file and nothing else.

The companion is the same for every player. It has the original game's monsters
for everybody, these files' included when they say `base = true` (Mortamor's
claws: the cartridge has them, unlisted). Any other is a mod's: the game sends it
to the companion with its data (`src/hooks/monster_report.h`), and the server
takes only what its owner approved, by the hash of what the game sends. Any change
to one, or to the cartridge's data for it, needs a new approval
(`tools/approve_added.py` in the companion's repository, with the
`companion/relay_monsters.bin` the game leaves in its data folder).

What a player has of a monster (defeats, drops, Eye for Trouble) is kept in the
save under the file's name: do not rename a file once it is released.

| Key | What |
|---|---|
| `number` | Its number in the list, 308 to 999, its own. The game's go up to 307 |
| `base` | `true` for a monster of the original game. Not for a mod's |
| `ids` | The monster ids whose defeats count for it; the page shows the first |
| `haunts` | Optional: the list number whose haunts it shows. None without it |
| `beside` | Optional: the list number of the boss it fights beside (companion) |
| `family` | 0 to 13, as in the game's list. Needed when the game's list has no record of the first id |
| `model` | The battle model's code, like `b108b`. Needed in the same case. The companion shows the original game's models only |
| `place` | Optional: where the page puts the model, `[x, y, z]`, for one the cartridge gives no good place. `[-2, -0.35, 0]` is the usual, for a monster that stands on the ground; one that floats goes lower. The camera is at z 10 |
| `[name]` | By language. Needed in the same case; otherwise the game's own name shows |
| `[page1]` | The description, by language |
| `[page2]` | Optional: the one Eye for Trouble adds, by language |

Languages are `en` (needed), `fr`, `de`, `it`, `es` and `ja`; English stands in
for a missing one. Write accents as they are. The game wraps the text, but for
Japanese, which needs a `\n` where a line ends.

A file only lists a monster. Its stats, moves, drops and model are the game's
own data for its ids; a monster the game has no data for needs that added first.
