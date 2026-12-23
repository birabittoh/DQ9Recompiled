"""The monsters added to the Defeated Monster List: res/monsters/*.toml, one
each (res/monsters/README.md). Read by gen-monsters.py, and those of
the original game (base) by the companion's gen_data.py."""
import glob
import os
import re
import tomllib

FOLDER = os.path.normpath(os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "res", "monsters"))
LANGS = ("en", "fr", "de", "it", "es", "ja")
GAME_NUMBERS = 307
KEYS = {"number", "base", "ids", "haunts", "beside", "family", "model", "place", "name", "page1", "page2"}


def text(monster, table, lang):
    """The name or a page in a language, else in English, else None."""
    texts = monster.get(table, {})
    return texts.get(lang) or texts.get("en")


def load(folder=FOLDER):
    """[{key, number, ids, ...}] by number; exits on a mistake in a file."""
    out, numbers, ids = [], {}, {}
    for path in sorted(glob.glob(os.path.join(folder, "*.toml"))):
        key = os.path.splitext(os.path.basename(path))[0]

        def need(ok, what):
            if not ok:
                raise SystemExit(f"{path}: {what}")

        with open(path, "rb") as f:
            m = tomllib.load(f)
        need(re.fullmatch(r"[a-z0-9_.-]{1,64}", key), "the file's name is to be a-z, 0-9, _, . or -, up to 64")
        need(not set(m) - KEYS, f"unknown {sorted(set(m) - KEYS)}")
        n = m.get("number")
        need(isinstance(n, int) and GAME_NUMBERS < n <= 999, f"number is to be {GAME_NUMBERS + 1} to 999")
        need(n not in numbers, f"number {n} is {numbers.get(n)}'s")
        numbers[n] = key
        need(m.get("ids") and all(isinstance(i, int) and 0 < i < 0x8000 for i in m["ids"]), "ids are to be monster ids")
        for i in m["ids"]:
            need(i not in ids, f"id {i} is {ids.get(i)}'s")
            ids[i] = key
        need(m.get("page1", {}).get("en"), "[page1] needs en")
        need(isinstance(m.get("base", False), bool), "base is to be true or false")
        need("family" not in m or 0 <= m["family"] <= 13, "family is to be 0 to 13")
        need(len(m.get("model", "")) < 8, "model is a code of up to 7 letters")
        place = m.get("place", [0, 0, 0])
        need(isinstance(place, list) and len(place) == 3 and all(type(v) in (int, float) and abs(v) < 100 for v in place),
             "place is to be three numbers")
        for table in ("name", "page1", "page2"):
            need(not set(m.get(table, {})) - set(LANGS), f"[{table}] has a language that is none of {LANGS}")
        out.append({"key": key, **m})
    return sorted(out, key=lambda m: m["number"])
