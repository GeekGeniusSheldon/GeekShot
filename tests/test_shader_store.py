"""The PC's shared shader cache for development game folders (scripts/devtools/shadercache.py, used by dev.py packs):
its key, a seed that clones only what a folder lacks, and a publish that leaves the store read-only.

python -I -B tests/test_shader_store.py
"""
import os
import shutil
import stat
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "scripts"))
from devtools import packs, shadercache  # noqa: E402


def check(what, ok):
    if not ok:
        raise SystemExit("FAIL: " + what)


def write(p, data):
    os.makedirs(os.path.dirname(p), exist_ok=True)
    with open(p, "wb") as f:
        f.write(data)


def main():
    tmp = tempfile.mkdtemp(prefix="shader-store-", dir=os.environ.get("TMPDIR"))
    try:
        # the key: the GPU and the driver manifests are in it; nothing else of the environment
        sysfs = os.path.join(tmp, "drm")
        write(os.path.join(sysfs, "card0", "device", "vendor"), b"0x10de\n")
        write(os.path.join(sysfs, "card0", "device", "device"), b"0x2204\n")
        icd = os.path.join(tmp, "icd")
        write(os.path.join(icd, "nv.json"), b'{"ICD": {"library_path": "libnv.so"}}')
        kw = dict(sysfs=sysfs, nvidia=os.path.join(tmp, "none"), icd_dirs=[icd])
        k1 = shadercache.driver_key({}, **kw)
        check("the key is stable", k1 == shadercache.driver_key({"PATH": "x"}, **kw))
        check("VK_ICD_FILENAMES is in the key", k1 != shadercache.driver_key({"VK_ICD_FILENAMES": "a.json"}, **kw))
        write(os.path.join(sysfs, "card0", "device", "device"), b"0x2206\n")
        check("another GPU is another key", k1 != shadercache.driver_key({}, **kw))
        check("a stamp that names a folder is refused", shadercache.folder(tmp, "../x", k1) is None)
        check("an empty stamp is refused", shadercache.folder(tmp, "", k1) is None)
        check("off when set to 0", shadercache.root({"LONGSHOT_SHADER_STORE_DEV": "0"}) is None)

        # seed and publish
        store = shadercache.folder(os.path.join(tmp, "store"), "abc123", k1)
        game = os.path.join(tmp, "game", "cache")
        write(os.path.join(game, "longshot_programs.bin"), b"programs")
        write(os.path.join(game, "longshot_options.ini"), b"not a cache")
        done = shadercache.publish(game, store, packs.is_cache)
        check("only caches are published", done == ["longshot_programs.bin"])
        mode = os.stat(os.path.join(store, "longshot_programs.bin")).st_mode
        check("the store's files are read-only", not mode & (stat.S_IWUSR | stat.S_IWGRP | stat.S_IWOTH))
        check("an equal file is not written again", shadercache.publish(game, store, packs.is_cache) == [])
        check("no temporary file is left", sorted(os.listdir(store)) == ["longshot_programs.bin"])
        write(os.path.join(game, "longshot_programs.bin"), b"programs, grown")
        check("a grown file replaces the store's", shadercache.publish(game, store, packs.is_cache) == ["longshot_programs.bin"])

        rt = os.path.join(tmp, "rt", "cache")
        write(os.path.join(rt, "longshot_vk_pipelines.bin"), b"mine")
        write(os.path.join(store, "longshot_vk_pipelines.bin"), b"theirs")
        os.chmod(os.path.join(store, "longshot_vk_pipelines.bin"), 0o444)
        done = shadercache.seed(rt, store, packs.is_cache, packs.clone)
        check("a seed brings only what the folder lacks", done == ["longshot_programs.bin"])
        with open(os.path.join(rt, "longshot_vk_pipelines.bin"), "rb") as f:
            check("a folder's own cache is never replaced", f.read() == b"mine")
        p = os.path.join(rt, "longshot_programs.bin")
        check("the seeded copy is the folder's to write", os.stat(p).st_mode & stat.S_IWUSR)
        with open(p, "ab") as f:
            f.write(b"!")
        with open(os.path.join(store, "longshot_programs.bin"), "rb") as f:
            check("writing the copy leaves the store as it was", f.read() == b"programs, grown")
        check("a missing store seeds nothing", shadercache.seed(rt, os.path.join(tmp, "nope"), packs.is_cache, packs.clone) == [])

    finally:
        shutil.rmtree(tmp, ignore_errors=True)
    print("ok")


if __name__ == "__main__":
    main()
