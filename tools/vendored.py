#!/usr/bin/env python3
# /// script
# requires-python = ">=3.10"
# ///
"""The third party code copied into firmware/third_party/ must be exactly the pinned upstream files
plus our patches in tools/patches/, so anyone can see what we changed (the Helix MP3 decoder's licence
asks for that too) and nothing changes there unnoticed.

  vendored.py check      (offline; run by firmware/check.sh) each folder with its patches reversed must
                         equal the upstream files listed in tools/patches/vendored-upstream.sha256: no
                         file missing, none extra (apart from our own files named below), every hash equal
  vendored.py upstream   (network) download each upstream at its pinned commit from GitHub and check the
                         same list against it: proves the list is the real upstream
  vendored.py manifest   rewrite the list from the folders with their patches reversed (after a deliberate
                         upgrade or a new patch; then run `upstream`)

Applying and reversing patches uses `git apply` in a temporary folder outside any repository."""
import hashlib
import io
import shutil
import subprocess
import sys
import tarfile
import tempfile
import urllib.request
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
PATCHES = ROOT / "tools" / "patches"
MANIFEST = PATCHES / "vendored-upstream.sha256"

# folder, upstream (GitHub owner/repo, commit, the subfolder our folder copies), our patches,
# and our own files in the folder (not upstream's)
VENDORED = [
    ("firmware/third_party/btstack", "bluekitchen/btstack", "51e11ce3692abfe31b4ee3d66cffdeb1ae1626f2", "",
     ["btstack-l2cap-refusal-cids.patch"], []),
    ("firmware/third_party/helix-mp3", "ultraembedded/libhelix-mp3", "0a0e067", "",
     ["helix-mp3-local.patch"], ["UPSTREAM.md"]),
    ("firmware/third_party/sbc-bluedroid", "bluekitchen/btstack", "51e11ce3692abfe31b4ee3d66cffdeb1ae1626f2",
     "3rd-party/bluedroid/decoder", ["sbc-bluedroid-local.patch"], ["UPSTREAM.md", "LICENSE"]),
    ("firmware/third_party/micro-ecc", "kmackay/micro-ecc", "541b3a78026420a3e369c4c9281c396b5e531113", "",
     [], ["uecc_p192.c", "uecc_p192.h"]),
]


def sha(b):
    return hashlib.sha256(b).hexdigest()


def reversed_tree(tmp):
    """the vendored folders copied under tmp with our patches reversed; {path: sha256} of upstream's
    files (our own files left out)"""
    for d, *_ in VENDORED:
        shutil.copytree(ROOT / d, tmp / d, ignore=shutil.ignore_patterns("__pycache__", "*.pyc"))
    for d, _, _, _, patches, _ in VENDORED:
        for p in patches:
            r = subprocess.run(["git", "apply", "-R", str(PATCHES / p)], cwd=tmp, capture_output=True, text=True)
            if r.returncode:
                sys.exit(f"vendored: tools/patches/{p} does not reverse cleanly on {d}: the folder changed without "
                         f"its patch being updated ({r.stderr.strip()[:300]})")
    out = {}
    for d, _, _, _, _, ours in VENDORED:
        for f in sorted((tmp / d).rglob("*")):
            rel = f.relative_to(tmp / d)
            if f.is_file() and str(rel) not in ours:
                out[f"{d}/{rel}"] = sha(f.read_bytes())
    return out


def read_manifest():
    m = {}
    for ln in MANIFEST.read_text().splitlines():
        if ln and not ln.startswith("#"):
            h, p = ln.split(None, 1)
            m[p] = h
    return m


def compare(have, want, what):
    missing = sorted(set(want) - set(have))
    extra = sorted(set(have) - set(want))
    bad = sorted(p for p in set(have) & set(want) if have[p] != want[p])
    for name, lst in (("missing", missing), ("not in the list", extra), ("different", bad)):
        for p in lst[:20]:
            print(f"FAIL {what}: {name}: {p}")
    return not (missing or extra or bad)


def cmd_check():
    with tempfile.TemporaryDirectory() as td:
        have = reversed_tree(Path(td))
    ok = compare(have, read_manifest(), "upstream plus patches")
    n = sum(len(p) for *_, p, _ in VENDORED)
    print(f"{'ok' if ok else 'FAIL'}   firmware/third_party: {len(have)} files equal the pinned upstream once the "
          f"{n} patches of tools/patches are reversed (our own files apart)")
    return 0 if ok else 1


def cmd_manifest():
    with tempfile.TemporaryDirectory() as td:
        have = reversed_tree(Path(td))
    lines = ["# SHA-256 of the upstream files copied into firmware/third_party/ (tools/vendored.py manifest;",
             "# checked offline by `vendored.py check`, against GitHub by `vendored.py upstream`)"]
    lines += [f"{h}  {p}" for p, h in sorted(have.items())]
    MANIFEST.write_text("\n".join(lines) + "\n")
    print(f"vendored: {len(have)} files written to {MANIFEST.relative_to(ROOT)}")
    return 0


def cmd_upstream():
    want = read_manifest()
    have = {}
    got = {}
    for d, repo, commit, sub, _, _ in VENDORED:
        key = (repo, commit)
        if key not in got:
            url = f"https://codeload.github.com/{repo}/tar.gz/{commit}"
            print(f"vendored: downloading {url}")
            req = urllib.request.Request(url, headers={"User-Agent": "vendored-check/1.0"})
            with urllib.request.urlopen(req, timeout=120) as r:
                got[key] = r.read()
        with tarfile.open(fileobj=io.BytesIO(got[key])) as t:
            for m in t.getmembers():
                if not m.isfile():
                    continue
                path = m.name.split("/", 1)[1] if "/" in m.name else m.name     # drop "<repo>-<commit>/"
                if sub:
                    if not path.startswith(sub + "/"):
                        continue
                    path = path[len(sub) + 1:]
                p = f"{d}/{path}"
                if p in want:
                    have[p] = sha(t.extractfile(m).read())
    missing = sorted(set(want) - set(have))
    bad = sorted(p for p in have if have[p] != want[p])
    for p in missing[:20]:
        print(f"FAIL not found upstream: {p}")
    for p in bad[:20]:
        print(f"FAIL differs from upstream: {p}")
    ok = not (missing or bad)
    print(f"{'ok' if ok else 'FAIL'}   the list of {len(want)} files matches the pinned upstream on GitHub")
    return 0 if ok else 1


def main():
    cmd = sys.argv[1] if len(sys.argv) > 1 else ""
    if cmd == "check":
        return cmd_check()
    if cmd == "manifest":
        return cmd_manifest()
    if cmd == "upstream":
        return cmd_upstream()
    print(__doc__)
    return 2


if __name__ == "__main__":
    sys.exit(main())
