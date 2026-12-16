#!/usr/bin/env python3
"""Rewrite the version / last_updated of the RefFix UniStore entry for a new release.

Used by .github/workflows/ci.yml after a release is published, so Universal-Updater
can show its "update available" mark. Only edits unistore/GodMode9_RefFix.unistore.
Usage: python3 unistore/update_unistore.py <build number>
"""
import datetime
import json
import os
import sys

PATH = os.path.join(os.path.dirname(os.path.abspath(__file__)), "GodMode9_RefFix.unistore")


def main() -> int:
    if len(sys.argv) != 2 or not sys.argv[1].isdigit():
        print("usage: update_unistore.py <build number>", file=sys.stderr)
        return 2
    build = int(sys.argv[1])
    with open(PATH, encoding="utf-8") as f:
        store = json.load(f)
    entries = store.get("storeContent", [])
    if len(entries) != 1 or "info" not in entries[0]:
        print("unexpected UniStore layout; not changed", file=sys.stderr)
        return 1
    info = entries[0]["info"]
    version = "build%d" % build
    if info.get("version") == version:
        print("already %s; not changed" % version)
        return 0
    info["version"] = version
    info["last_updated"] = datetime.datetime.now(datetime.timezone.utc).strftime("%Y-%m-%d at %H:%M (UTC)")
    store["storeInfo"]["revision"] = int(store["storeInfo"].get("revision", 0)) + 1
    with open(PATH, "w", encoding="utf-8") as f:
        json.dump(store, f, ensure_ascii=False, indent=2)
        f.write("\n")
    print("set version %s, revision %d" % (version, store["storeInfo"]["revision"]))
    return 0


if __name__ == "__main__":
    sys.exit(main())
