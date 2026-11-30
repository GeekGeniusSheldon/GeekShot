"""The PC's shared shader cache for development game folders: one read-only set of the game's shader caches per
translator, driver and GPU, outside every game folder, in the development folder's stores/shaders/<translator
stamp>/<driver key>/.

    a base is seeded from it before its preparation (seed), unless --seed names a folder
    a runtime whose cache/ is empty is seeded from it (seed)
    a base's prepared or warmed caches are published into it (publish)

Read-only: a game folder gets copy-on-write clones of its files (packs.clone), never the files themselves, so no run
writes into the store; a publish writes each file as a new temporary file, made read-only, then moved over the old one,
so a reader never sees half a file. A wrong cache costs time, never correctness: every file is stamped by the game
(the program cache's format and translator stamp, gpu/vk/vk_progcache.cpp; the pipeline cache's pcache_stamp.h and the
driver's own header), and a stamp that does not match is not used: the game prepares again. The key only keeps the
right files together.

LONGSHOT_SHADER_STORE_DEV=0 turns it off; LONGSHOT_SHADER_STORE_DEV=<folder> moves it.
"""
import hashlib
import os
import tempfile

from . import common

OFF = "0"


def root(environ=None):
    """The store's folder, or None when it is off"""
    v = (environ if environ is not None else os.environ).get("LONGSHOT_SHADER_STORE_DEV", "")
    if v == OFF:
        return None
    return v or common.dev_path("stores/shaders")


def _read(path):
    try:
        with open(path, encoding="utf-8", errors="replace") as f:
            return f.read().strip()
    except OSError:
        return None


def _manifest_line(path):
    """A Vulkan driver manifest with its library's size and write time (a driver update is another key)"""
    line = path
    try:
        st = os.stat(path)
        line += " %d %d" % (st.st_size, int(st.st_mtime))
        import json
        with open(path, encoding="utf-8") as f:
            lib = json.load(f).get("ICD", {}).get("library_path", "")
    except (OSError, ValueError, AttributeError):
        return line
    if lib:
        cands = [lib] if os.path.isabs(lib) else (
            [os.path.join(os.path.dirname(path), lib)] if os.sep in lib else
            [os.path.join(d, lib) for d in ("/usr/lib", "/usr/lib64", "/usr/lib/x86_64-linux-gnu", "/lib/x86_64-linux-gnu",
                                            "/usr/local/lib")])
        for c in cands:
            try:
                st = os.stat(c)
                return line + " %s %d %d" % (c, st.st_size, int(st.st_mtime))
            except OSError:
                pass
    return line


def driver_text(environ=None, sysfs="/sys/class/drm", nvidia="/proc/driver/nvidia/version", icd_dirs=None):
    """What the caches were made for, read with no Vulkan call (as the builder's shaders.rs driver_id): the switches that
    pick the drivers, each driver manifest with its library, NVIDIA's version and each GPU's vendor and device"""
    env = environ if environ is not None else os.environ
    out = ["%s=%s" % (v, env[v]) for v in ("VK_DRIVER_FILES", "VK_ICD_FILENAMES", "VK_ADD_DRIVER_FILES") if env.get(v)]
    if icd_dirs is None:
        home = env.get("XDG_DATA_HOME") or os.path.join(env.get("HOME", ""), ".local", "share")
        icd_dirs = [os.path.join(d, "vulkan", "icd.d") for d in
                    ["/etc"] + (env.get("XDG_DATA_DIRS") or "/usr/local/share:/usr/share").split(":") + [home]]
    for d in icd_dirs:
        try:
            names = sorted(os.listdir(d))
        except OSError:
            continue
        out += [_manifest_line(os.path.join(d, n)) for n in names]
    v = _read(nvidia)
    if v:
        out.append(v.splitlines()[0])
    gpus = []
    try:
        cards = [n for n in os.listdir(sysfs) if n.startswith("card") and n[4:].isdigit()]
    except OSError:
        cards = []
    for c in cards:
        vendor, device = _read(os.path.join(sysfs, c, "device", "vendor")), _read(os.path.join(sysfs, c, "device", "device"))
        if vendor and device:
            gpus.append("%s:%s" % (vendor, device))
    out.append("gpus " + " ".join(sorted(gpus)))
    if env.get("LONGSHOT_SHADER_STORE"):
        out.append("LONGSHOT_SHADER_STORE=" + env["LONGSHOT_SHADER_STORE"])
    return "\n".join(out) + "\n"


def driver_key(environ=None, **kw):
    return hashlib.sha1(driver_text(environ, **kw).encode()).hexdigest()[:16]


def folder(store, translator, driver):
    """<store>/<translator>/<driver>, or None for a stamp that is not one (it would name another folder)"""
    if not store or not translator or len(translator) > 128 or not translator.isalnum() or not translator.isascii():
        return None
    return os.path.join(store, translator, driver)


def seed(cache_dir, src, is_cache, clone):
    """The store folder src's caches cloned into cache_dir where it has none of that name: the names cloned"""
    done = []
    try:
        names = sorted(os.listdir(src))
    except OSError:
        return done
    for n in names:
        s, t = os.path.join(src, n), os.path.join(cache_dir, n)
        if not is_cache(n) or os.path.islink(s) or not os.path.isfile(s) or os.path.lexists(t):
            continue
        os.makedirs(cache_dir, exist_ok=True)
        clone(s, t)
        os.chmod(t, 0o644)   # (the game folder's copy is its own to write)
        done.append(n)
    return done


def publish(cache_dir, dst, is_cache):
    """cache_dir's caches written into the store folder dst, each read-only, through a temporary file moved over the
    old one: the names written (a file equal to the store's is left)"""
    done = []
    try:
        names = sorted(os.listdir(cache_dir))
    except OSError:
        return done
    for n in names:
        s, t = os.path.join(cache_dir, n), os.path.join(dst, n)
        if not is_cache(n) or os.path.islink(s) or not os.path.isfile(s) or os.path.islink(t):
            continue
        if os.path.isfile(t) and _same(s, t):
            continue
        os.makedirs(dst, exist_ok=True)
        fd, tmp = tempfile.mkstemp(prefix=n + ".", suffix=".tmp", dir=dst)
        try:
            with os.fdopen(fd, "wb") as out, open(s, "rb") as f:
                while True:
                    b = f.read(1 << 22)
                    if not b:
                        break
                    out.write(b)
            os.chmod(tmp, 0o444)
            os.replace(tmp, t)
        except OSError:
            if os.path.exists(tmp):
                os.unlink(tmp)
            raise
        done.append(n)
    return done


def _same(a, b):
    if os.path.getsize(a) != os.path.getsize(b):
        return False
    with open(a, "rb") as fa, open(b, "rb") as fb:
        while True:
            x, y = fa.read(1 << 20), fb.read(1 << 20)
            if x != y:
                return False
            if not x:
                return True
