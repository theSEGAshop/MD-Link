#!/usr/bin/env python3
"""The lock on the patcher page: run before every publish. If anything here fails, the live page stays as it was.

Only the public page may go out, so a page made for testing, or anything left over from one, is refused.
"""
import json
import re
import sys
from pathlib import Path

ROOT = Path(sys.argv[1] if len(sys.argv) > 1 else "patcher")
MARKER = "<!-- MD-LINK-PACKED-DATA -->"
OFFLINE = "dist/md-link-patcher-offline.html"
RECIPE_FILE = {"format", "version", "recipes"}
RECIPE = {"gameName", "romSize", "sha256", "outputSize", "changes", "codeBlocks", "notes"}
GAME_LISTS = ["games.json", "lonely.json"]
errors = []


def need(ok, text):
    if not ok:
        errors.append(text)


def read(name):
    return (ROOT / name).read_text(encoding="utf-8")


try:
    # 1. Only the files that belong here
    for path in sorted(p for p in ROOT.rglob("*") if p.is_file()):
        name = path.relative_to(ROOT).as_posix()
        known = name in ["index.html", OFFLINE, "README.md", "CREDITS.md", *GAME_LISTS] or re.fullmatch(r"recipes/[a-z0-9-]+\.json|adapter/[\w.-]+", name)
        need(known, f"{name}: not one of the page's files")

    # 2. Recipes: every one is on a list, every one on a list is here, and none has extra fields
    listed = set()
    for name in GAME_LISTS:
        for game in json.loads(read(name))["games"]:
            for version in game["versions"]:
                if version.get("recipe"):
                    listed.add(version["recipe"])
    here = {p.relative_to(ROOT).as_posix() for p in (ROOT / "recipes").glob("*.json")}
    need(listed, "no recipes at all")
    need(not listed - here, f"missing recipes: {sorted(listed - here)}")
    need(not here - listed, f"recipes that aren't on a list: {sorted(here - listed)}")
    for name in sorted(here):
        data = json.loads(read(name))
        extra = set(data) - RECIPE_FILE
        for recipe in data["recipes"]:
            extra |= set(recipe) - RECIPE
        need(not extra, f"{name}: fields that don't belong: {sorted(extra)}")

    # 3. The page itself is the public one
    index = read("index.html")
    need(index.count(MARKER) == 1, "index.html: this is not the public page (a downloaded copy, perhaps?)")
    need(not re.search(r"PRIVATE GOLD|Private \d+\s*(:|<)|self-?play", index, re.I), "index.html: this is a testing page")

    # 4. The download is that same page with those same files in it
    if index.count(MARKER) == 1:
        offline = read(OFFLINE)
        before, after = index.split(MARKER)
        start, end = "<script>window.MD_LINK_PACKED = ", ";</script>"
        if offline.startswith(before + start) and offline.endswith(end + after):
            packed = json.loads(offline[len(before + start):len(offline) - len(end + after)])
            need(packed["gamesJson"] == read("games.json"), "download: its games list isn't the page's")
            need(packed.get("lonelyJson") == read("lonely.json"), "download: its Lonely mode list isn't the page's")
            need(packed["recipes"] == {name: read(name) for name in listed & here}, "download: its recipes aren't the page's")
            need(set(packed) <= {"gamesJson", "lonelyJson", "recipes", "files"}, "download: something extra inside")
        else:
            need(False, "download: not made from this index.html")
except (OSError, ValueError, KeyError, TypeError) as error:
    errors.append(f"could not check the page: {error!r}")

for text in errors:
    print("STOPPED:", text)
if errors:
    sys.exit(1)
print(f"The public page, with {len(listed)} recipes. Good to publish.")
