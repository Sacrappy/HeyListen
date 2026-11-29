# Copyright (C) 2026 Sacrappy
# Additional terms under GNU GPL v3 section 7(b): see ADDITIONAL-TERMS.md

"""The mod manager's core: ONE implementation that the Windows launcher (C#), the Linux launcher (Python) and the tests all use.

    python -m hookshot_builder.mods <command> --game <game folder> [...]       (from engine/builder/py)
    python -I mods.py <command> --game <game folder> [...]                     (a release ships the file as tools/modmgr/mods.py)

    list                              every mod: name, kind, on or off, order, size, the files it replaces, its manifest, conflicts
    enable <name> | disable <name>    a mod is off when its folder's name starts with - (the convention the game and the builder read)
    order <name> [<name> ...]         the load order, lowest priority first: the LAST mod that has a file wins
    remove <name>                     moves the mod to mods/.removed/ (nothing is deleted)
    install <zip or folder> [--name N] [--replace] [--off]
                                      a local archive or folder, written as if it were hostile (see SAFE INSTALL below)
    needs-rebuild                     true when the enabled code (exeFS) mods differ from what the game was last built with
    catalogue list | install <id> | set-url <url>     the catalogue (see CATALOGUE below)

Every command prints ONE JSON object on stdout ({"ok": true, ...} or {"ok": false, "error": "..."}, exit 0 or 1) and never asks anything.

The mods folder is <game folder>/mods (HOS_MODS=<dir> when set, as the game reads it). A mod is a folder holding romfs/ or exefs/ at any depth
up to 4 (host/mods.c and nx2/exefs_mods.py read the same way). Optional mod.json beside them: name, version, author, description, page_url,
license, game_build.

ORDER. mods/mods.json ({"version": 1, "order": [names, lowest priority first], "catalogue_url": ...}) is the manager's own state, and every
command that changes something also writes mods/load_order.txt, one enabled mod's name per line in the same order: that plain list is what the
game reads at run time (host/mods.c), so the game and the manager agree. A mod that is in neither list (a folder put there by hand) comes
BEFORE the listed ones, in the order of its name (the old rule: the name that sorts last wins). The builder's code mods do not depend on the
order: two code mods that write the same byte differently are refused (nx2/exefs_mods.py), and `list` reports that before the build.
"""
import argparse
import datetime
import hashlib
import json
import os
import re
import shutil
import stat
import sys
import unicodedata
import zipfile

OFF_PREFIXES = ("-", "_")      # (a folder whose name starts with one of these is off; the manager writes "-")
MAX_DEPTH = 4                  # (how deep a mod may sit: the game's rule, host/mods.c)
ORDER_FILE = "mods.json"
LOAD_ORDER_FILE = "load_order.txt"
REMOVED_DIR = ".removed"
STAGING_PREFIX = ".installing-"
BUILT_RECORD = ".hookshot_code_mods_built"   # (in the game folder, written by nx2/make_game.py: what the last build applied)
STATE_FILE = ".hookshot_code_mods"           # ("on" or "off": the builder's Code mods option)
DEFAULT_CATALOGUE_URL = "https://raw.githubusercontent.com/Sacrappy/HeyListen/main/mods/catalogue.json"

# --- limits of a safe install (module level, so that a test can lower them) -------------------------------------------------
MAX_ENTRIES = 30000            # (entries in an archive, folders included)
MAX_FILES = 20000              # (files that are installed)
MAX_FILE_BYTES = 1 << 30       # (one file: 1 GiB)
MAX_TOTAL_BYTES = 4 << 30      # (everything an archive writes: 4 GiB)
MAX_RATIO = 2000               # (an entry bigger than 1 MiB that was packed more than this many times is a bomb)
MAX_PATH_CHARS = 200           # (a path inside a mod)
MAX_COMPONENT_CHARS = 100
MAX_MODS_PER_ARCHIVE = 100
MAX_MANIFEST_BYTES = 64 * 1024
MAX_LISTED_FILES = 2000        # (the files `list` names per mod; the count is always whole)

MODULE_NAMES = ["rtld", "main", "sdk"] + ["subsdk%d" % i for i in range(10)]
WINDOWS_PROGRAMS = (".exe", ".dll", ".bat", ".cmd", ".com", ".scr", ".msi", ".ps1", ".psm1", ".vbs", ".vbe", ".wsf", ".jar", ".lnk", ".url",
                    ".sh", ".so", ".dylib", ".app", ".cpl", ".hta", ".reg", ".appimage", ".py", ".pyc", ".js")
SWITCH_PROGRAMS = (".nro", ".nso", ".nrr", ".nca")   # (a console program: nothing here runs it; kept, with a warning)
RESERVED = {"con", "prn", "aux", "nul", "conin$", "conout$", "clock$"} | {"com%d" % i for i in range(1, 10)} | {"lpt%d" % i for i in range(1, 10)}
RESERVED |= {"com¹", "com²", "com³", "lpt¹", "lpt²", "lpt³"}
BAD_CHARS = set('<>:"|?*')


class ModError(Exception):
    """A refusal or a failure with a message a player can read"""


# --- the folders -------------------------------------------------------------------------------------------------------------

def mods_root(game):
    return os.environ.get("HOS_MODS") or os.path.join(game, "mods")


def _is_link(path):
    try:
        st = os.lstat(path)
    except OSError:
        return False
    if stat.S_ISLNK(st.st_mode):
        return True
    return bool(getattr(st, "st_file_attributes", 0) & 0x400)   # (a Windows junction or other reparse point)


def _base(component):
    """A folder's name without the off prefix"""
    return component[1:] if component.startswith(OFF_PREFIXES) else component


def find_mods(root):
    """[{folder, path, name, off_self, off_parent}] the mods of a folder: the same finding as host/mods.c and nx2/exefs_mods.py. name is the
    folder's relative path with '/' and without the off prefix of its last part. An ancestor folder with an off prefix turns its mods off"""
    found = []
    if root and os.path.isdir(root):
        _scan_top(root, found)
    return found


def _scan_top(root, found):
    try:
        names = sorted(os.listdir(root))
    except OSError:
        return
    for n in names:
        p = os.path.join(root, n)
        if n.startswith(".") or not os.path.isdir(p) or _is_link(p):
            continue
        _scan_sub(root, n, 1, False, found)


def _scan_sub(root, rel, depth, off_parent, found):
    """rel (a folder at this depth): a mod, or a folder to look into. off_parent: an ancestor's name starts with an off prefix"""
    d = os.path.join(root, rel)
    if os.path.isdir(os.path.join(d, "romfs")) or os.path.isdir(os.path.join(d, "exefs")):
        comps = rel.replace(os.sep, "/").split("/")
        found.append({"folder": "/".join(comps), "path": d, "name": "/".join(comps[:-1] + [_base(comps[-1])]),
                      "off_self": comps[-1].startswith(OFF_PREFIXES), "off_parent": off_parent})
        return
    if depth >= MAX_DEPTH:
        return
    last = rel.replace(os.sep, "/").split("/")[-1]
    try:
        names = sorted(os.listdir(d))
    except OSError:
        return
    for n in names:
        p = os.path.join(d, n)
        if n.startswith(".") or not os.path.isdir(p) or _is_link(p):
            continue
        _scan_sub(root, os.path.join(rel, n), depth + 1, off_parent or last.startswith(OFF_PREFIXES), found)


def _read_json(path):
    try:
        with open(path, encoding="utf-8") as f:
            data = json.load(f)
        return data if isinstance(data, dict) else {}
    except (OSError, ValueError):
        return {}


def _write_atomic(path, text):
    os.makedirs(os.path.dirname(path), exist_ok=True)
    tmp = path + ".tmp"
    with open(tmp, "w", encoding="utf-8", newline="\n") as f:
        f.write(text)
    os.replace(tmp, path)


def read_state(root):
    st = _read_json(os.path.join(root, ORDER_FILE))
    order = st.get("order")
    st["order"] = [n for n in order if isinstance(n, str)] if isinstance(order, list) else []
    return st


def effective_order(names, saved):
    """The mod names (all of them) lowest priority first: the ones the order list does not know, by name (case ignored), then the listed ones"""
    known = set(names)
    listed = []
    for n in saved:
        if n in known and n not in listed:
            listed.append(n)
    rest = sorted((n for n in names if n not in listed), key=lambda n: n.lower())
    return rest + listed


def _write_state(root, mods, order, extra=None):
    """mods.json (the manager's) and load_order.txt (what the game reads: the enabled mods, lowest priority first)"""
    st = read_state(root)
    st.update(extra or {})
    st["version"] = 1
    st["order"] = order
    _write_atomic(os.path.join(root, ORDER_FILE), json.dumps(st, indent=1, ensure_ascii=False) + "\n")
    on = {m["name"] for m in mods if m["enabled"]}
    lines = ["# Written by the mod manager: the mods that are on, the LAST one wins when two have the same file.",
             "# A mod this list does not name comes before them, in the order of its name."]
    lines += [n for n in order if n in on]
    _write_atomic(os.path.join(root, LOAD_ORDER_FILE), "\n".join(lines) + "\n")


# --- reading a mod -----------------------------------------------------------------------------------------------------------

def _clip(v, n):
    return v.strip()[:n] if isinstance(v, str) else ""


def read_manifest(folder):
    """(the sanitised mod.json or None, a problem text or "")"""
    p = os.path.join(folder, "mod.json")
    if not os.path.isfile(p) or _is_link(p):
        return None, ""
    try:
        if os.path.getsize(p) > MAX_MANIFEST_BYTES:
            return None, "mod.json is bigger than %d KB: ignored" % (MAX_MANIFEST_BYTES // 1024)
        with open(p, encoding="utf-8-sig") as f:
            data = json.load(f)
    except (OSError, ValueError) as e:
        return None, "mod.json is not readable (%s): ignored" % e
    if not isinstance(data, dict):
        return None, "mod.json is not a JSON object: ignored"
    out = {}
    for key, alias, cap in (("name", (), 100), ("version", (), 40), ("author", (), 100), ("description", (), 2000),
                            ("license", ("licence",), 100), ("catalogue_id", (), 64)):
        for k in (key,) + alias:
            if k in data and isinstance(data[k], str) and data[k].strip():
                out[key] = _clip(data[k], cap)
                break
    for k in ("page_url", "page", "url"):
        if isinstance(data.get(k), str) and re.match(r"https?://", data[k].strip(), re.I):
            out["page_url"] = _clip(data[k], 500)
            break
    gb = data.get("game_build", data.get("game_builds"))
    if isinstance(gb, str) and gb.strip():
        out["game_build"] = [_clip(gb, 80)]
    elif isinstance(gb, list):
        out["game_build"] = [_clip(x, 80) for x in gb if isinstance(x, str) and x.strip()][:20]
    return out, ""


def _walk_files(d):
    """[(relative path with '/', size)] of the regular files under d (links are left out, as the game does)"""
    out = []
    stack = [(d, "")]
    while stack:
        cur, rel = stack.pop()
        try:
            with os.scandir(cur) as it:
                entries = sorted(it, key=lambda e: e.name)
        except OSError:
            continue
        for e in entries:
            r = rel + e.name if not rel else rel + "/" + e.name
            try:
                if e.is_symlink() or _is_link(e.path):
                    continue
                if e.is_dir(follow_symlinks=False):
                    stack.append((e.path, r))
                elif e.is_file(follow_symlinks=False):
                    out.append((r, e.stat(follow_symlinks=False).st_size))
            except OSError:
                continue
    return out


def code_patch_files(folder):
    """[(file name, path)] of the exefs patches of a mod folder (.ips, .pchtxt), by name; and the other files of its exefs"""
    d = os.path.join(folder, "exefs")
    patches, others = [], []
    if os.path.isdir(d) and not _is_link(d):
        for n in sorted(os.listdir(d), key=str.lower):
            p = os.path.join(d, n)
            if not os.path.isfile(p) or _is_link(p):
                continue
            if n.lower().endswith((".ips", ".pchtxt")):
                patches.append((n, p))
            else:
                others.append(n)
    return patches, others


def fingerprint(folder):
    """What a build of the code mod depends on: the SHA-256 of its patch files' names and bytes (nx2/exefs_mods.py writes the same)"""
    patches, _ = code_patch_files(folder)
    h = hashlib.sha256()
    for n, p in patches:
        with open(p, "rb") as f:
            data = f.read()
        h.update(n.lower().encode("utf-8") + b"\0" + hashlib.sha256(data).digest())
    return h.hexdigest() if patches else ""


def _nx2_module():
    """nx2/exefs_mods.py, when it can be found (the source tree or a release's tools folder): its readers of .ips and .pchtxt"""
    here = os.path.dirname(os.path.abspath(__file__))
    for rel in (("..", "nx2"), ("..", "..", "..", "nx2"), ("..", "..", "nx2")):
        p = os.path.normpath(os.path.join(here, *rel, "exefs_mods.py"))
        if os.path.isfile(p):
            import importlib.util
            spec = importlib.util.spec_from_file_location("hookshot_exefs_mods", p)
            mod = importlib.util.module_from_spec(spec)
            sys.modules.setdefault("hookshot_exefs_mods", mod)
            spec.loader.exec_module(mod)
            return mod
    return None


def inspect_mods(game):
    """The whole picture of a game folder's mods: [mod rows in load order], the conflicts, and the folders' paths"""
    root = mods_root(game)
    found = find_mods(root)
    state = read_state(root)
    by_name = {}
    for m in found:
        by_name.setdefault(m["name"], []).append(m)
    names = list(by_name)
    order = effective_order(names, state["order"])
    rows = []
    for m in found:
        enabled = not m["off_self"] and not m["off_parent"]
        files = _walk_files(m["path"])
        romfs = [(r[len("romfs/"):], s) for r, s in files if r.startswith("romfs/")]
        exefs = [(r[len("exefs/"):], s) for r, s in files if r.startswith("exefs/")]
        patches, others = code_patch_files(m["path"])
        kind = "both" if (os.path.isdir(os.path.join(m["path"], "romfs")) and os.path.isdir(os.path.join(m["path"], "exefs"))) else \
            ("exefs" if os.path.isdir(os.path.join(m["path"], "exefs")) else "romfs")
        manifest, problem = read_manifest(m["path"])
        warnings = [problem] if problem else []
        if len(by_name[m["name"]]) > 1:
            warnings.append("another mod folder has the same name (%s): rename one of them" % ", ".join(x["folder"] for x in by_name[m["name"]]))
        if m["off_parent"] and not m["off_self"]:
            warnings.append("a folder above it is off, which turns it off: the manager cannot switch it alone")
        for n in others:
            low = n.lower()
            if low in MODULE_NAMES:
                warnings.append("exefs/%s is a program that hooks the game while it runs: a recompiled game cannot run it, the builder lists it "
                                "as NOT USED" % n)
            elif low == "main.npdm":
                warnings.append("exefs/main.npdm is not read by the recompiled game")
            else:
                warnings.append("exefs/%s is not a code patch (.ips or .pchtxt): not used" % n)
        rows.append({
            "name": m["name"], "folder": m["folder"], "kind": kind, "enabled": enabled, "locked": bool(m["off_parent"]),
            "order": 0, "size": sum(s for _, s in files), "files": len(files),
            "replaces": [r for r, _ in romfs[:MAX_LISTED_FILES]], "replaces_total": len(romfs),
            "code_patches": [n for n, _ in patches], "manifest": manifest, "warnings": warnings, "conflicts": [],
            "_path": m["path"], "_romfs": [r for r, _ in romfs],
        })
    pos = {n: i + 1 for i, n in enumerate(order)}
    rows.sort(key=lambda r: (pos[r["name"]], r["folder"]))
    for r in rows:
        r["order"] = pos[r["name"]]
    conflicts = []
    # RomFS: two enabled mods with the same file (the game's key: lower case, '/'); the one later in the order wins
    owners = {}
    for r in rows:
        if not r["enabled"] or r["kind"] == "exefs":
            continue
        for rel in r["_romfs"]:
            owners.setdefault(rel.lower(), []).append((r["name"], rel))
    per_pair = {}
    for key, who in owners.items():
        names_ = []
        for n, _ in who:
            if n not in names_:
                names_.append(n)
        if len(names_) > 1:
            per_pair.setdefault(tuple(names_), []).append(who[0][1])
    for names_, rels in sorted(per_pair.items()):
        conflicts.append({"type": "romfs", "mods": list(names_), "winner": names_[-1], "files": rels[:50], "count": len(rels),
                          "text": "%d file(s) are in %s: %s wins (the later one in the order), for example %s" %
                                  (len(rels), " and ".join(names_), names_[-1], rels[0])})
    # code: two enabled mods that write the same byte of the same module differently (the builder refuses that)
    conflicts += _code_conflicts([r for r in rows if r["enabled"] and r["code_patches"]], warn=lambda r, t: r["warnings"].append(t))
    for c in conflicts:
        for n in c["mods"]:
            for r in rows:
                if r["name"] == n:
                    r["conflicts"].append(c["text"])
    return rows, conflicts, root


def _code_conflicts(rows, warn):
    out = []
    nx2 = _nx2_module() if rows else None
    if not rows:
        return out
    if nx2 is None:
        for r in rows:
            warn(r, "the code patches could not be compared (nx2/exefs_mods.py was not found)")
        return out
    seen = {}   # (build id, offset) -> (value, mod name)
    found = {}  # (mod a, mod b) -> [build id, first offset, count]
    for r in rows:
        for n, p in [(n, os.path.join(r["_path"], "exefs", n)) for n in r["code_patches"]]:
            kind = "ips" if n.lower().endswith(".ips") else "pchtxt"
            try:
                bid, recs, _notes = nx2.read_patch(n, p, kind)
            except (nx2.PatchError, OSError, ValueError) as e:
                warn(r, "exefs/%s cannot be read: %s (the build stops until the mod is off)" % (n, e))
                continue
            own = {}
            for off, value in recs:
                for i, b in enumerate(value):
                    own[off + i] = b
            for off, b in own.items():
                old = seen.get((bid, off))
                if old and old[1] != r["name"] and old[0] != b:
                    key = (old[1], r["name"])
                    f = found.setdefault(key, [bid, off, 0])
                    f[2] += 1
                if not old or old[1] == r["name"]:
                    seen[(bid, off)] = (b, r["name"])
    for (a, b), (bid, off, count) in sorted(found.items()):
        out.append({"type": "code", "mods": [a, b], "winner": None, "build_id": bid[:16], "offset": off, "count": count,
                    "text": "%s and %s write %d byte(s) of the same module differently (the first at offset 0x%x): the build is refused "
                            "until one of them is off" % (a, b, count, off)})
    return out


def _public(row):
    return {k: v for k, v in row.items() if not k.startswith("_")}


# --- needs-rebuild -----------------------------------------------------------------------------------------------------------

def read_built(game):
    """{mod name: fingerprint} the last build applied, or None when the folder has no record (a build older than the manager)"""
    p = os.path.join(game, BUILT_RECORD)
    if not os.path.isfile(p):
        return None
    data = _read_json(p)
    cm = data.get("code_mods")
    return {k: str(v) for k, v in cm.items()} if isinstance(cm, dict) else None


def needs_rebuild(game):
    rows, _conflicts, _root = inspect_mods(game)
    want = {}
    for r in rows:
        if r["enabled"] and r["code_patches"]:
            want[r["name"]] = fingerprint(r["_path"])
    built = read_built(game)
    option_on = False
    try:
        with open(os.path.join(game, STATE_FILE)) as f:
            option_on = f.read().strip() == "on"
    except OSError:
        pass
    added, removed, changed, reason = [], [], [], ""
    if option_on and built is None:
        # (built with the option on by a build older than the record: what it applied is not known)
        need, reason = True, "this game was built before the manager kept a record of its code mods"
    else:
        applied = built if (option_on and built is not None) else {}   # (the option off: nothing was applied, whatever the record says)
        added = sorted(n for n in want if n not in applied)
        removed = sorted(n for n in applied if n not in want)
        changed = sorted(n for n in want if n in applied and applied[n] != want[n])
        need = bool(added or removed or changed)
        if need:
            reason = ("code mods are on in the manager but the game was built without them" if not option_on and want
                      else "the code mods differ from the ones the game was built with")
    return {"needs_rebuild": need, "reason": reason, "added": added, "removed": removed, "changed": changed,
            "code_mods": "on" if want else "off", "enabled_code_mods": sorted(want)}


# --- the commands that change something ----------------------------------------------------------------------------------------

def _find(rows, name):
    hits = [r for r in rows if r["name"] == name or r["folder"] == name]
    if not hits:
        raise ModError("no mod is named %r" % name)
    if len(hits) > 1:
        raise ModError("two mod folders have the name %r: rename one of them first" % name)
    return hits[0]


def _rewrite_state(game, extra=None, order=None):
    rows, _c, root = inspect_mods(game)
    names = []
    for r in rows:
        if r["name"] not in names:
            names.append(r["name"])
    if order is None:
        order = [r["name"] for r in sorted({r["name"]: r for r in rows}.values(), key=lambda r: r["order"])]
    _write_state(root, rows, order, extra)
    return rows


def cmd_list(game):
    rows, conflicts, root = inspect_mods(game)
    rb = needs_rebuild(game)
    return {"ok": True, "game": game, "mods_folder": root, "mods": [_public(r) for r in rows], "conflicts": conflicts,
            "needs_rebuild": rb["needs_rebuild"], "rebuild": rb, "catalogue_url": read_state(root).get("catalogue_url") or DEFAULT_CATALOGUE_URL}


def _toggle(game, name, on):
    rows, _c, root = inspect_mods(game)
    r = _find(rows, name)
    if r["locked"]:
        raise ModError("%s sits inside a folder that is off: switch that folder, or move the mod out of it" % name)
    if r["enabled"] == on:
        return {"ok": True, "name": r["name"], "enabled": on, "changed": False}
    parent, last = os.path.split(r["_path"])
    new_last = _base(last) if on else "-" + last
    target = os.path.join(parent, new_last)
    if os.path.lexists(target):
        raise ModError("cannot rename the folder: %s already exists" % new_last)
    os.rename(r["_path"], target)
    _rewrite_state(game)
    rb = needs_rebuild(game)
    return {"ok": True, "name": r["name"], "enabled": on, "changed": True, "needs_rebuild": rb["needs_rebuild"]}


def cmd_enable(game, name):
    return _toggle(game, name, True)


def cmd_disable(game, name):
    return _toggle(game, name, False)


def cmd_order(game, names):
    rows, _c, root = inspect_mods(game)
    have = []
    for r in rows:
        if r["name"] not in have:
            have.append(r["name"])
    for n in names:
        if n not in have:
            raise ModError("no mod is named %r" % n)
    if len(set(names)) != len(names):
        raise ModError("a mod is named twice")
    # (the names given are put in that order, as the last of the list; the others keep their place before them)
    current = effective_order(have, read_state(root)["order"])
    order = [n for n in current if n not in names] + list(names)
    _rewrite_state(game, order=order)
    return {"ok": True, "order": order}


def cmd_move(game, name, delta):
    """One step up (delta -1: lower priority) or down in the order: what the launchers' arrows do"""
    rows, _c, root = inspect_mods(game)
    have = []
    for r in rows:
        if r["name"] not in have:
            have.append(r["name"])
    if name not in have:
        raise ModError("no mod is named %r" % name)
    order = effective_order(have, read_state(root)["order"])
    i = order.index(name)
    j = i + delta
    if 0 <= j < len(order):
        order[i], order[j] = order[j], order[i]
    _rewrite_state(game, order=order)
    return {"ok": True, "order": order}


def _unique_removed(root, flat):
    rd = os.path.join(root, REMOVED_DIR)
    os.makedirs(rd, exist_ok=True)
    stamp = datetime.datetime.now().strftime("%Y%m%d-%H%M%S")
    cand = os.path.join(rd, "%s-%s" % (flat, stamp))
    n = 1
    while os.path.lexists(cand):
        n += 1
        cand = os.path.join(rd, "%s-%s-%d" % (flat, stamp, n))
    return cand


def cmd_remove(game, name):
    rows, _c, root = inspect_mods(game)
    r = _find(rows, name)
    dest = _unique_removed(root, r["name"].replace("/", "__"))
    os.rename(r["_path"], dest)
    _rewrite_state(game)
    return {"ok": True, "name": r["name"], "moved_to": dest, "note": "nothing was deleted: the folder is in mods/.removed, put it back to undo"}


# --- SAFE INSTALL ------------------------------------------------------------------------------------------------------------

class Entry:
    """One thing in an archive or a folder: name (as the source spells it), kind "file" or "dir", size, how to read it"""
    def __init__(self, name, kind, size, opener, packed=0):
        self.name, self.kind, self.size, self.opener, self.packed = name, kind, size, opener, packed


def _check_component(c, full):
    if c in ("", ".."):
        raise ModError("%r: a path with an empty or '..' part" % full)
    if len(c) > MAX_COMPONENT_CHARS:
        raise ModError("%r: a name longer than %d characters" % (full, MAX_COMPONENT_CHARS))
    for ch in c:
        if ch in BAD_CHARS or ord(ch) < 32 or ord(ch) == 127 or unicodedata.category(ch) in ("Cc", "Cf", "Cs", "Co", "Cn"):
            raise ModError("%r: a character that is not allowed in a file name" % full)
    if c[-1] in ". ":
        raise ModError("%r: a name ending with a dot or a space" % full)
    stem = c.split(".")[0].rstrip(" ").lower()
    if stem in RESERVED:
        raise ModError("%r: a name Windows keeps for a device (%s)" % (full, stem))


def safe_parts(name):
    """The parts of an archive path, or ModError: no absolute path, drive, '..', device name, stream, control character or empty part"""
    if "\x00" in name:
        raise ModError("a path with a NUL character")
    p = name.replace("\\", "/")
    if p.startswith("/") or (len(p) >= 2 and p[1] == ":") or p.startswith("//"):
        raise ModError("%r: an absolute path or a drive" % name)
    if p.endswith("/"):
        p = p[:-1]
    parts = [c for c in p.split("/")]
    out = []
    for c in parts:
        if c == ".":
            continue
        _check_component(c, name)
        out.append(c)
    if not out:
        raise ModError("%r: an empty path" % name)
    if len("/".join(out)) > MAX_PATH_CHARS:
        raise ModError("%r: a path longer than %d characters" % (name, MAX_PATH_CHARS))
    return out


def valid_mod_name(name):
    """A mod's folder name, or ModError. No leading - _ . (those mean off or hidden), no separators, not a device name"""
    if not isinstance(name, str) or not name.strip():
        raise ModError("a mod needs a name")
    if name != name.strip() or len(name) > 64:
        raise ModError("%r: a mod name is at most 64 characters, without spaces at its ends" % name)
    if "/" in name or "\\" in name:
        raise ModError("%r: a mod's name cannot hold a slash" % name)
    if name[0] in "-_." or name.lower() in (ORDER_FILE, LOAD_ORDER_FILE):
        raise ModError("%r: a mod's name cannot start with - _ or . (those mean off or hidden), or be a file the manager keeps" % name)
    _check_component(name, name)
    return name


def _suggest_name(text):
    n = re.sub(r"[^\w .()+,'!#@~\[\]-]", "_", text, flags=re.UNICODE).strip(" .-_")[:64].strip(" .-_")
    return n or "mod"


def zip_entries(path):
    """The entries of a zip, with every header check that does not need the data (links, devices, passwords, methods, bombs)"""
    try:
        z = zipfile.ZipFile(path)
    except (zipfile.BadZipFile, OSError, ValueError) as e:
        raise ModError("%s is not a readable zip archive (%s)" % (os.path.basename(path), e))
    infos = z.infolist()
    if len(infos) > MAX_ENTRIES:
        raise ModError("the archive has %d entries (the limit is %d)" % (len(infos), MAX_ENTRIES))
    out = []
    for zi in infos:
        mode = (zi.external_attr >> 16) & 0xFFFF
        is_dir = zi.filename.endswith(("/", "\\")) or stat.S_ISDIR(mode)
        if mode and not is_dir and stat.S_IFMT(mode) not in (0, stat.S_IFREG):
            raise ModError("%r is a %s, not a plain file: archives with links or devices are refused" %
                           (zi.filename, "link" if stat.S_ISLNK(mode) else "special file"))
        if zi.create_system == 0 and (zi.external_attr & 0x400):
            raise ModError("%r is a link (a reparse point): archives with links are refused" % zi.filename)
        if zi.flag_bits & 0x1:
            raise ModError("%r is password protected: an archive that needs a password is refused" % zi.filename)
        if zi.compress_type not in (zipfile.ZIP_STORED, zipfile.ZIP_DEFLATED):
            raise ModError("%r uses a compression method that is not accepted (only stored and deflate)" % zi.filename)
        if not is_dir and zi.file_size > (1 << 20) and zi.compress_size and zi.file_size / zi.compress_size > MAX_RATIO:
            raise ModError("%r is packed %dx smaller: that is how a zip bomb looks, refused" % (zi.filename, zi.file_size // zi.compress_size))
        out.append(Entry(zi.filename, "dir" if is_dir else "file", zi.file_size, (lambda zi=zi: z.open(zi)), zi.compress_size))
    return out, z


def folder_entries(path):
    """The entries of a folder, the same shape. A link or a device is refused"""
    out = []
    root = os.path.abspath(path)
    count = 0
    for d, dirs, files in os.walk(root, followlinks=False):
        for n in sorted(dirs):
            p = os.path.join(d, n)
            if _is_link(p):
                raise ModError("%s is a link: folders with links are refused" % os.path.relpath(p, root))
            out.append(Entry(os.path.relpath(p, root).replace(os.sep, "/") + "/", "dir", 0, None))
        for n in sorted(files):
            p = os.path.join(d, n)
            st = os.lstat(p)
            if _is_link(p) or not stat.S_ISREG(st.st_mode):
                raise ModError("%s is a link or a special file: folders with those are refused" % os.path.relpath(p, root))
            out.append(Entry(os.path.relpath(p, root).replace(os.sep, "/"), "file", st.st_size, (lambda p=p: open(p, "rb"))))
        count = len(out)
        if count > MAX_ENTRIES:
            raise ModError("the folder has more than %d entries" % MAX_ENTRIES)
    return out


def plan_install(entries, default_name, forced_name=None):
    """Checks every name and decides what is installed, before anything is written. Returns
    ({mod name: {"files": [(parts under the mod, Entry)], "manifest": Entry or None}}, [warnings], [notes])"""
    files = {}       # (casefolded path) -> parts
    prefixes = {}    # mod root parts -> {"files": [], "manifest": None}
    seen_dirs = set()
    items = []
    for e in entries:
        parts = safe_parts(e.name)
        key = "/".join(unicodedata.normalize("NFC", c).casefold() for c in parts)
        if e.kind == "dir":
            seen_dirs.add(key)
            continue
        if key in files:
            raise ModError("%r and %r have the same name apart from the case: refused (the game folds the case, Windows too)" %
                           (e.name, "/".join(files[key])))
        files[key] = parts
        items.append((parts, key, e))
    keys = set(files)
    for key in keys | seen_dirs:
        pk = key.rsplit("/", 1)[0] if "/" in key else ""
        while pk:
            if pk in keys:
                raise ModError("%r is a file and a folder at once" % pk)
            pk = pk.rsplit("/", 1)[0] if "/" in pk else ""
    if len(items) > MAX_FILES:
        raise ModError("the archive holds %d files (the limit is %d)" % (len(items), MAX_FILES))
    total = 0
    warnings, notes = [], []
    manifests = []
    for parts, key, e in items:
        if e.size > MAX_FILE_BYTES:
            raise ModError("%r is %d MB: the limit for one file is %d MB" % (e.name, e.size >> 20, MAX_FILE_BYTES >> 20))
        total += e.size
        if total > MAX_TOTAL_BYTES:
            raise ModError("the archive unpacks to more than %d MB (the limit): refused" % (MAX_TOTAL_BYTES >> 20))
        idx = next((i for i, c in enumerate(parts) if c.lower() in ("romfs", "exefs")), None)
        if idx is None:
            if parts[-1].lower() == "mod.json":
                manifests.append((tuple(parts[:-1]), e))
            else:
                notes.append("%s: not inside a romfs or exefs folder: not installed" % "/".join(parts))
            continue
        if idx == len(parts) - 1:
            raise ModError("%r is a file named like a mod's folder (romfs or exefs)" % e.name)
        prefix = tuple(parts[:idx])
        kind = parts[idx].lower()
        rest = parts[idx + 1:]
        slot = prefixes.setdefault(prefix, {"files": [], "manifest": None})
        low = rest[-1].lower()
        if kind == "exefs":
            if len(rest) > 1:
                notes.append("%s: exefs holds files, not folders: not installed" % "/".join(parts))
                continue
            if low.endswith((".ips", ".pchtxt")):
                pass
            elif low in MODULE_NAMES:
                warnings.append("%s is a program that hooks the game while it runs (exlaunch, Skyline): a recompiled game has no instructions "
                                "to rewrite in memory, so it cannot work. It is installed; the builder lists it as NOT USED" % "/".join(rest))
            elif low == "main.npdm":
                warnings.append("main.npdm describes the console's permissions: the recompiled game does not read it. It is installed")
            else:
                notes.append("%s: not a code patch (.ips or .pchtxt): not installed" % "/".join(parts))
                continue
        else:
            if low.endswith(WINDOWS_PROGRAMS):
                warnings.append("%s is a program or a script: nothing in HeyListen ever runs it and it would do nothing in a mod, so it is NOT "
                                "installed" % "/".join(parts))
                continue
            if low.endswith(SWITCH_PROGRAMS):
                warnings.append("%s is a console program: a recompiled game cannot run it. It is installed and does nothing" % "/".join(parts))
        slot["files"].append((tuple([kind] + rest), e))
    if not prefixes:
        raise ModError("this is not a mod: it has no romfs or exefs folder (a mod: <name>/romfs/... or <name>/exefs/...)")
    if len(prefixes) > MAX_MODS_PER_ARCHIVE:
        raise ModError("the archive holds %d mods (the limit is %d)" % (len(prefixes), MAX_MODS_PER_ARCHIVE))
    for pref, e in manifests:
        if pref in prefixes:
            if e.size > MAX_MANIFEST_BYTES:
                notes.append("mod.json is bigger than %d KB: ignored" % (MAX_MANIFEST_BYTES // 1024))
            else:
                prefixes[pref]["manifest"] = e
        else:
            notes.append("%s: not beside a romfs or exefs folder: not installed" % "/".join(pref + ("mod.json",)))
    if forced_name is not None and len(prefixes) > 1:
        raise ModError("the archive holds %d mods: --name works for one" % len(prefixes))
    plan = {}
    for pref, slot in prefixes.items():
        if forced_name is not None:
            name = valid_mod_name(forced_name)
        elif pref:
            name = pref[-1]
            try:
                valid_mod_name(name)
            except ModError:
                name = _suggest_name(name)
        else:
            name = _suggest_name(default_name)
        if name.lower() in {n.lower() for n in plan}:
            raise ModError("two mods of the archive would be named %r" % name)
        valid_mod_name(name)
        plan[name] = slot
    return plan, warnings, notes


def _copy_stream(src, dst_path, size_cap, budget):
    """Writes src to dst_path (a new file, never overwritten) counting the real bytes: a header that lies cannot go past the caps"""
    n = 0
    flags = os.O_WRONLY | os.O_CREAT | os.O_EXCL | getattr(os, "O_BINARY", 0) | getattr(os, "O_NOFOLLOW", 0)
    fd = os.open(dst_path, flags, 0o644)
    with os.fdopen(fd, "wb") as out:
        while True:
            chunk = src.read(1 << 20)
            if not chunk:
                break
            n += len(chunk)
            budget[0] += len(chunk)
            if n > size_cap or budget[0] > MAX_TOTAL_BYTES:
                raise ModError("an entry unpacked to more than its header said: refused (a damaged or hostile archive)")
            out.write(chunk)
    return n


def install(game, source, name=None, replace=False, enable=True):
    """The safe install: a zip file or a folder into mods/<name>/ of the game folder. Returns the result dict; raises ModError"""
    source = os.path.abspath(source)
    root = mods_root(game)
    z = None
    if os.path.isdir(source):
        entries = folder_entries(source)
        default = os.path.basename(source)
    elif os.path.isfile(source):
        entries, z = zip_entries(source)
        default = os.path.splitext(os.path.basename(source))[0]
    else:
        raise ModError("%s does not exist" % source)
    try:
        plan, warnings, notes = plan_install(entries, default, name)
        rows, _c, _r = inspect_mods(game) if os.path.isdir(root) else ([], [], root)
        taken = {r["name"].lower(): r for r in rows}
        for n in plan:
            if n.lower() in taken and not replace:
                raise ModError("a mod named %r is already installed (install it again with the replace option to swap it)" % n)
        need = sum(e.size for slot in plan.values() for _p, e in slot["files"])
        os.makedirs(root, exist_ok=True)
        free = shutil.disk_usage(root).free
        if need + (64 << 20) > free:
            raise ModError("not enough free space: the mod needs %d MB and the disk has %d MB" % (need >> 20, free >> 20))
        staging = os.path.join(root, STAGING_PREFIX + "%d-%s" % (os.getpid(), hashlib.sha1(os.urandom(8)).hexdigest()[:8]))
        os.mkdir(staging)
        budget = [0]
        try:
            for n, slot in plan.items():
                base = os.path.join(staging, n)
                for parts, e in slot["files"]:
                    dest = os.path.join(base, *parts)
                    if os.path.commonpath([os.path.abspath(dest), os.path.abspath(base)]) != os.path.abspath(base):
                        raise ModError("%r would leave the mod's folder" % e.name)
                    os.makedirs(os.path.dirname(dest), exist_ok=True)
                    with e.opener() as src:
                        _copy_stream(src, dest, min(e.size, MAX_FILE_BYTES), budget)
                if slot["manifest"] is not None:
                    with slot["manifest"].opener() as src:
                        _copy_stream(src, os.path.join(base, "mod.json"), MAX_MANIFEST_BYTES, budget)
            for n in plan:
                for r in [x for x in rows if x["name"].lower() == n.lower()]:
                    dest = _unique_removed(root, r["name"].replace("/", "__"))
                    os.rename(r["_path"], dest)
                final = os.path.join(root, n if enable else "-" + n)
                if os.path.lexists(final):
                    raise ModError("%s already exists in the mods folder" % os.path.basename(final))
                os.rename(os.path.join(staging, n), final)
        finally:
            shutil.rmtree(staging, ignore_errors=True)
    finally:
        if z is not None:
            z.close()
    # the new mods go last in the order (highest priority), as a player expects of the mod just added
    rows2, _c2, root2 = inspect_mods(game)
    have = []
    for r in rows2:
        if r["name"] not in have:
            have.append(r["name"])
    cur = effective_order(have, read_state(root2)["order"])
    order = [n for n in cur if n not in plan] + [n for n in plan]
    _write_state(root2, rows2, order)
    rb = needs_rebuild(game)
    return {"ok": True, "installed": sorted(plan), "enabled": bool(enable), "warnings": warnings, "notes": notes,
            "needs_rebuild": rb["needs_rebuild"]}


# --- the command line ---------------------------------------------------------------------------------------------------------

def _out(obj):
    sys.stdout.write(json.dumps(obj, ensure_ascii=False) + "\n")
    sys.stdout.flush()


def main(argv=None):
    for stream in (sys.stdout, sys.stderr):
        try:
            stream.reconfigure(encoding="utf-8", errors="replace")
        except (AttributeError, ValueError):
            pass
    p = argparse.ArgumentParser(prog="hookshot_builder.mods", description=__doc__.split("\n")[0])
    p.add_argument("command", choices=["list", "enable", "disable", "order", "move", "remove", "install", "needs-rebuild", "catalogue"])
    p.add_argument("args", nargs="*")
    p.add_argument("--game", required=True, help="the game folder (its mods folder is <game>/mods)")
    p.add_argument("--name", help="install: the mod's folder name (default: the archive's top folder or its file name)")
    p.add_argument("--replace", action="store_true", help="install: swap a mod of the same name (the old one goes to mods/.removed)")
    p.add_argument("--off", action="store_true", help="install: leave the new mod off")
    p.add_argument("--url", help="catalogue: the index's URL for this call (the setting is mods.json's catalogue_url)")
    p.add_argument("--search", default="", help="catalogue list: words that the name, author or description must have")
    a = p.parse_args(argv)
    game = os.path.abspath(a.game)
    try:
        if not os.path.isdir(game):
            raise ModError("the game folder %s does not exist" % game)
        c = a.command
        if c == "list":
            res = cmd_list(game)
        elif c in ("enable", "disable", "remove"):
            if len(a.args) != 1:
                raise ModError("%s needs one mod name" % c)
            res = {"enable": cmd_enable, "disable": cmd_disable, "remove": cmd_remove}[c](game, a.args[0])
        elif c == "order":
            if not a.args:
                raise ModError("order needs the mod names, lowest priority first")
            res = cmd_order(game, a.args)
        elif c == "move":
            if len(a.args) != 2 or a.args[1] not in ("up", "down"):
                raise ModError("move needs a mod name and up or down")
            res = cmd_move(game, a.args[0], -1 if a.args[1] == "up" else 1)
        elif c == "install":
            if len(a.args) != 1:
                raise ModError("install needs one zip file or folder")
            res = install(game, a.args[0], name=a.name, replace=a.replace, enable=not a.off)
        elif c == "needs-rebuild":
            res = dict(needs_rebuild(game), ok=True)
        else:
            res = catalogue_command(game, a)
        _out(res)
        return 0
    except ModError as e:
        _out({"ok": False, "error": str(e)})
        return 1
    except OSError as e:
        _out({"ok": False, "error": "the file system said: %s" % e})
        return 1


def catalogue_command(game, a):
    raise ModError("the catalogue is not available in this build")


if __name__ == "__main__":
    sys.exit(main())
