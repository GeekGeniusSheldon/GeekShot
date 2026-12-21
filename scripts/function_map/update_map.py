"""A map of every lifted game function and every native rewrite: which functions are rewritten on main, which an open
pull request rewrites, which someone has claimed, and the busiest ones nobody has yet (README.md beside this file).

    python -I scripts/function_map/update_map.py [--work DIR] [--out DIR] [--no-forge] [--add-targets N]
    python -I scripts/function_map/update_map.py --demo --out DIR     (synthetic data: no build, no forge)

It writes map.json, map.data.js, map.html and REPORT.md to --out (default: the development folder's function-map/,
`dev.py paths home`). LOCAL ONLY: what it writes holds the game's function addresses, sizes and names, made from a
build of the game; never commit, upload or post it. --demo writes made-up data of the same shape, which may be shown.
Sources: the build's work folder (gen/functions.txt, image/), the game's code index (scripts/re.py index), this
checkout's --ref (game/sites/sites.toml, host/, assets/profiles/guest.profile.xz), the forge's open pull requests (../Tooling/scripts/forge.py), and claims.json in --out.
"""
import argparse, bisect, collections, hashlib, itertools, json, lzma, os, re, shutil, sqlite3, statistics, subprocess, sys, tempfile, time, tomllib
from pathlib import Path
import numpy as np

HERE = Path(__file__).resolve().parent
GIT = HERE.parents[1]
sys.path.insert(0, str(HERE.parent))
from devtools import common  # noqa: E402

PY = sys.executable
FORGE = GIT.parent / "Tooling/scripts/forge.py"
REPO = "MagicBeanDev/Longshot"
REF = "origin/main"
CLAIMS_HELP = ("Hand-edited claims; they override update_map.py's automatic data. Key: a function (f_80029240, 0x80029240 "
               "or 80029240; any address inside a function counts as that function) or a range 'f_81b00000-f_81c00000' "
               "(every function whose entry is in it, end excluded). status: done | pr | claimed | target | unclaimed "
               "(target: a next target nobody has yet, still counted as open; --add-targets N adds the busiest). "
               "Optional: dev, pr (number), switch, note. Run update_map.py again after editing. Keys starting with _ are ignored.")

# Merged native work found on main, by site name (sites.toml) -> switch, dev, PR. A PR the map once saw open is
# credited by itself when its sites reach main (cache/prs.json); add a row here only for work merged before that.
# Whole site names only: a module's other sites (cloth.time, cloth.solve: the high frame rate's) replace nothing.
CLOTH = ("HOS_NATIVE_CLOTH", "snaildev99", 2036)   # every site of CLOTH_RS's ENGINE table, the kernels' own callbacks
CLOTH_RS = "game/crates/cloth/src/lib.rs"
MAIN_SITES = {
    "occ.raster": ("HOS_NATIVE_OCC_RASTER", "siantm", 2903),
    "zstd.stream": ("HOS_NATIVE_ZSTD", "GummiNaomi", 1402),
    "zstd.frames": ("HOS_NATIVE_ZSTD_FRAMES", "klimovich008", 155),
}
SYNC_FAST = ("HOS_NATIVE_SYNC_FAST", "klimovich008", 3750)  # HLE'd nn::os sync objects
SYNC_RE = re.compile(r"Mutex|ConditionVariable|Event|Semaphore|ReaderWriterLock|ReadLock|WriteLock")
PR_QUERIES = ["perf(native)", "HOS_NATIVE", "natively", "native kernel"]

FEATS = ["fp", "sync", "icall", "calls", "svc", "fpctl", "callers"]
INF = 1 << 62
KINDS = ["rendering", "animation", "physics/collision", "AI/actors", "gameplay", "effects/particles", "audio",
         "UI/text", "maths", "OS/system", "network/online", "video/movie", "input", "unknown"]
# Keyword per kind over the strings a function uses (lower case); order breaks ties (specific first).
KW = [
    ("effects/particles", r"vfx|ptcl|particle|emitter|effect|explosion"),
    ("physics/collision", r"hknp|hkcd|hcl[a-z]|/physics/|/cloth/|/geometry/|rigidbody|collision|collide|contact|raycast|constraint|shape type|broadphase|cloth|hkp[a-z]"),
    ("animation", r"hka[a-z]|/animation/|anim|skeleton|\bbone|pose|motion|\.ain\b|skl_|blendspace"),
    ("AI/actors", r"hkai|/navigation/|navmesh|pathfind|blackboard|\bai\b|ttai|_ai\b|npc|enemy|behavio|actor|avoidance|crowd"),
    ("audio", r"audio|sound|\bsnd|bgm|\bse_|voice|opus|vorbis|cri_|reverb|music|\batk\b"),
    ("UI/text", r"/ui/|harfbu|hb_|font|layout|screen|\blyt|message|\bpane\b|menu|widget|button|\bhud"),
    ("network/online", r"grpc|openssl|\bssl|protobuf|\.pb\.|http|socket|curl|/re2/|googleapis|ugc"),
    ("video/movie", r"movie|video|mkv|\bavc\b|h264"),
    ("input", r"\bhid\b|gyro|controller|\bpad\b|rumble|vibration|touch"),
    ("rendering", r"nvn|gfx|g3d|shader|texture|render|\bdraw|material|light|shadow|nvrm|nvstl|gpu|vertex|mesh|camera|viewport|occlu|cull|\bfog|bloom"),
    ("gameplay", r"game__|player|item|savedata|\bflag|quest|rupee|weapon|inventory|hookshot|ocarina|damage|attack"),
    ("maths", r"vector|matrix|quat|mat33|mat34|\bmath|sqrt|lerp|vec3"),
    ("OS/system", r"heap|memory|alloc|thread|mutex|file|resource|zstd|archive|sead|capacity|hkarray|container|serializ|reflect|/common/base|hash|\bjob\b|timer|monitor"),
]
KW = [(k, re.compile(r)) for k, r in KW]
# SDK export namespaces -> kind (the rest of the SDK: OS/system).
SDK_NS = [("audio", r"audio|atk|codec|opus|vorbis"), ("input", r"hid|irsensor|nfp"), ("video/movie", r"movie|mkvparser"),
          ("network/online", r"socket|ssl|nifm|web|friends|account|bcat|\bec\b|nsd|ldn|http|curl|prepo|nex|grpc"),
          ("rendering", r"nvn|NvRm|gpu|vi2?\b|image|gfx"), ("UI/text", r"swkbd|font|pl\b"),
          ("maths", r"^(a?(sin|cos|tan)h?f?|atan2f?|exp2?f?|logf?|log2f?|log10f?|powf?|sqrtf?|fmodf?|roundf?|floorf?|ceilf?|sincosf?|hypotf?)$")]
LIB_KIND = {"Havok Physics": "physics/collision", "Havok Cloth": "physics/collision", "Havok Geometry": "physics/collision",
            "Havok Navigation": "AI/actors", "Havok Animation": "animation", "Havok Common": "OS/system",
            "NintendoWare vfx3": "effects/particles", "NintendoWare ui": "UI/text", "protobuf": "network/online",
            "gRPC": "network/online", "OpenSSL": "network/online", "NVIDIA driver": "rendering", "CRI": "audio",
            "libunwind": "OS/system", "libc++abi": "OS/system"}
SITE_KIND = {"cloth": 2, "physics": 2, "rays": 2, "shapes": 2, "queries": 2, "anim": 1, "animation": 1,
             "actors": 3, "player": 3, "horse": 3, "navi": 3, "nav": 3, "steer": 3, "camera": 0,
             "sound": 6, "music": 6, "ocarina": 6, "song": 6, "render": 0, "present": 0, "output": 0, "shadow": 0,
             "light": 0, "texture": 0, "foliage": 0, "fog": 0, "dynres": 0, "jitter": 0, "occ": 0,
             "text": 7, "font": 7, "ui": 7, "hud": 7, "menu": 7, "layout": 7, "pause": 7, "pauseButtons": 7,
             "heap": 9, "barrier": 9, "frame": 9, "thread": 9, "pool": 9, "zstd": 9, "preload": 9, "ring": 9,
             "movie": 11, "items": 4, "rewards": 4, "rules": 4, "flags": 4, "state": 4, "spawn": 4, "saves": 4,
             "save": 4, "magic": 4, "jump": 4, "event": 4, "opening": 4, "time": 4, "turf": 4, "attach": 4,
             "wide": 0, "effect": 5, "vfx": 5, "fx": 5, "glue": 2, "bounds": 0, "visibility": 0, "crowd": 3}


def run(args, cwd=None, binary=False):
    r = subprocess.run(args, cwd=cwd, capture_output=True)
    if r.returncode:
        raise RuntimeError(f"{args[:4]}... failed: {r.stderr.decode(errors='replace')[:400]}")
    return r.stdout if binary else r.stdout.decode("utf-8", errors="replace")


def git_show(path, binary=False):
    return run(["git", "-C", str(GIT), "show", f"{REF}:{path}"], binary=binary)


def forge(*args):
    return run([PY, "-I", str(FORGE), "--repo", REPO, *args], cwd=GIT)


def engine_sites(rs):
    """The sites whose callbacks a native kernel crate registers to replace the game's code: its ENGINE table's names"""
    m = re.search(r"^const ENGINE\b.*?^\];", rs, re.M | re.S)
    return re.findall(r'^\s*\("([\w.]+)",', m.group(), re.M) if m else []


def replaces(doc):
    """Whether a site's doc in sites.toml says its callback can do the game's code's work in its place"""
    return bool(re.search(r"non-zero(?: has done|, .*\b(?:did|done|way out)\b)", doc))


def lib_of(path):
    """A source path -> a short library name for grouping."""
    u = path.replace("\\", "/")
    m = re.search(r"HavokSDK/([A-Za-z]+)/([A-Za-z]+)", u) or re.search(r"\.\./\.\./([A-Za-z]+)/([A-Za-z]+)", u)
    if m:
        return "Havok " + m.group(1)
    m = re.search(r"NintendoWare/([A-Za-z0-9]+)", u)
    if m:
        return "NintendoWare " + m.group(1)
    for key, name in (("openssl", "OpenSSL"), ("grpc", "gRPC"), ("/src/core/", "gRPC"), ("protobuf", "protobuf"),
                      ("re2", "gRPC"), (".pb.cc", "protobuf"), ("nvstl", "NVIDIA driver"), ("nvrm", "NVIDIA driver"),
                      ("/sead", "sead"), ("App/Program/", "game program"), ("cri_", "CRI"), ("Unwind", "libunwind"),
                      ("Dwarf", "libunwind"), ("cxa_", "libc++abi")):
        if key in u:
            return name
    return None


def main():
    global REF
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--work", help="a builder work folder of a full build (gen/functions.txt, image/); default: this "
                    "checkout's, `dev.py paths work`")
    ap.add_argument("--index", help="the game's code index, for each function's instruction ranges; default: the one "
                    "scripts/re.py index made of this game build")
    ap.add_argument("--out", help="where to write; default: <dev.py paths home>/function-map")
    ap.add_argument("--ref", default=REF, help="the commit whose sites, host code and profile count as main (default %(default)s)")
    ap.add_argument("--no-forge", action="store_true", help="skip the forge: reuse cache/prs.json as it is")
    ap.add_argument("--add-targets", type=int, metavar="N", help="add the N busiest open functions of low or medium "
                    "rewrite risk to claims.json as status target")
    ap.add_argument("--samples", nargs="+", metavar="RUN", help="sampled runs of this build (HOS_SAMPLE_ALL or HOS_PROFILE "
                    "folders, or their sample files): measured CPU time per function, per thread and per layer of overhead")
    ap.add_argument("--memory", metavar="RUN", help="the run folder the Memory view is made from: its game.log, its memory.json "
                    "(memory_map.py) and its load.json; default: the first of --samples with a memory.json, else with the log's lines")
    ap.add_argument("--maps", help="the linker maps of the build that ran (longshot-game.map, longshot_vk.map); default: "
                    "the work folder's build/")
    ap.add_argument("--rewrite-maps", metavar="DIR", help="the linker maps of another build whose native rewrites (lift_direct_<entry>.o) "
                    "the Code sizes view compares with --maps' compiled code; default: --maps' own")
    ap.add_argument("--readobj", help="llvm-readobj, to name system DLLs' frames (as perf.py cpu --readobj)")
    ap.add_argument("--demo", action="store_true", help="write made-up data of the same shape (for pictures and tests)")
    a = ap.parse_args()
    t0 = time.time()
    REF = a.ref
    if a.add_targets is not None and a.add_targets < 0:
        sys.exit("update_map: --add-targets takes 0 or more")
    OUT = Path(a.out or Path(common.dev_home()) / "function-map")
    for f in [OUT, OUT / "cache", OUT / "cache/prs.json", *(OUT / x for x in ("claims.json", "map.json", "map.data.js",
              "map.html", "REPORT.md"))]:   # (the map is made from the game: never into a checkout, nor through a link)
        outside(f)
    OUT.mkdir(parents=True, exist_ok=True)
    if a.demo:
        return write(demo(), OUT, time.time() - t0)
    W = Path(a.work or common.work_dir(common.ROOT))
    for f in ("gen/functions.txt", "image/image.json", "image/image.bin"):
        if not (W / f).exists():
            sys.exit(f"update_map: {W} has no {f}: give --work a full build's work folder")
    if not a.no_forge and not FORGE.exists():
        sys.exit(f"update_map: no {FORGE} (Tooling beside the checkout: mise run setup), or run with --no-forge")
    CACHE = OUT / "cache"
    CACHE.mkdir(exist_ok=True)
    claims_file = OUT / "claims.json"
    if not claims_file.exists():
        claims_file.write_text(json.dumps({"_help": CLAIMS_HELP}, indent=2) + "\n", encoding="utf-8")
    gaps = []  # what could not be mapped, for the report

    # ---- functions ----
    addr, ninsn, unit = [], [], []
    units = {}
    for line in open(W / "gen/functions.txt"):
        p = line.split()
        addr.append(int(p[0], 16))
        ninsn.append(int(p[1]))
        unit.append(units.setdefault(p[2], len(units)))
    N = len(addr)
    fa = np.array(addr, dtype=np.int64)
    js, b = (W / "image/image.json").read_bytes(), (W / "image/image.bin").read_bytes()
    img = json.loads(js)
    mods = [(m["name"], m["base"], m["base"] + m["size"]) for m in img["modules"]]
    modi = np.zeros(N, dtype=np.int64)
    for i, (_, lo, hi) in enumerate(mods):
        modi[(fa >= lo) & (fa < hi)] = i

    build = next(m["build_id"] for m in img["modules"] if m["name"] == "main").lower()   # (the game build sites key)
    index = Path(a.index or Path(os.environ.get("XDG_CACHE_HOME") or Path.home() / ".cache") / "longshot-dev/re" / build[:16] / "index.sqlite")
    again = f": make it with python -I scripts/re.py --builder <longshot-builder> index --image \"{W / 'image'}\" --work \"{W}\""
    if not index.is_file():
        sys.exit(f"update_map: no code index of this game build at {index}{again}")
    code = [(s["addr"], s["addr"] + s["size"]) for m in img["modules"] for s in m["segments"] if s["name"] == ".text"]
    try:
        runs, odd = read_runs(index, hashlib.sha256(js + b).hexdigest(), addr, ninsn, code)
    except (ValueError, sqlite3.Error) as e:
        sys.exit(f"update_map: {e}{again}")
    if odd:
        gaps.append(f"{odd} functions are not in the code index as in this build (code a mod's switch can bring back, or an index made by "
                    "another Longshot: index again): each is taken for one range from its entry, up to the next function, so its risk and calls are approximate")
    entry = {x: i for i, x in enumerate(addr)}

    def fn_of(x):   # (an entry's own function, else the first whose code x is in)
        return entry[x] if x in entry else next(iter(runs[0][(runs[1] <= x) & (x < runs[2])].tolist()), None)

    kind = np.full(N, KINDS.index("unknown"), dtype=np.int64)
    ksrc = np.zeros(N, dtype=np.int64)  # 0 none, 1 from its own names/strings, 2 guessed from neighbours
    lib = [None] * N
    name = {}

    # ---- names: SDK exports ----
    for nm, x in img["exports"].items():
        i = fn_of(x)
        if i is None or addr[i] != x:
            continue
        name.setdefault(i, nm)
        ns = re.match(r"_ZN?K?\d+(?:nn)?(\d+)?([A-Za-z_]+)", nm)
        key = ns.group(2) if ns else nm
        k = "OS/system"
        for kk, r in SDK_NS:
            if re.search(r, key) or re.search(r, nm[:40]):
                k = kk
                break
        kind[i] = KINDS.index(k)
        ksrc[i] = 1
    for i in range(N):  # modules without names: rtld and the SDK default to OS/system, subsdk0 (movie, opus) to video
        if ksrc[i] == 0 and mods[modi[i]][0] in ("rtld", "subsdk0"):
            kind[i] = KINDS.index("OS/system" if mods[modi[i]][0] == "rtld" else "video/movie")
            ksrc[i] = 1

    # ---- strings each function uses (ADRP + ADD pairs into rodata/data) ----
    B = img["base"]
    starts, texts = [], []
    for m in img["modules"]:
        for s in m["segments"]:
            if s["name"] in (".rodata", ".data"):
                for mm in re.finditer(rb"[\x20-\x7e]{4,}\x00", b[s["addr"] - B:s["addr"] - B + s["size"]]):
                    starts.append(s["addr"] + mm.start())
                    texts.append(mm.group()[:-1].decode())
    starts = np.array(starts, dtype=np.int64)
    uses = collections.defaultdict(set)
    feat = {k: np.zeros(N, dtype=np.int64) for k in FEATS}
    term = []   # the addresses of the branches that end a basic block (B, B.cond, CBZ/CBNZ, TBZ/TBNZ, BR, RET)
    for m in img["modules"]:
        t = next(s for s in m["segments"] if s["name"] == ".text")
        w = np.frombuffer(b, dtype="<u4", count=t["size"] // 4, offset=t["addr"] - B).astype(np.int64)
        own, at = code_of(runs, t["addr"], t["size"])
        w, pc = w[at], t["addr"] + 4 * at
        ia = np.nonzero((w & 0x9F000000) == 0x90000000)[0]
        rd = w[ia] & 31
        imm = (((w[ia] >> 5) & 0x7FFFF) << 2) | ((w[ia] >> 29) & 3)
        page = (pc[ia] & ~0xFFF) + (np.where(imm & (1 << 20), imm - (1 << 21), imm) << 12)
        for k in (1, 2, 3):
            j = np.minimum(ia + k, len(w) - 1)
            wj = w[j]
            sel = np.nonzero(((wj & 0xFFC00000) == 0x91000000) & (((wj >> 5) & 31) == rd))[0]
            tg = page[sel] + ((wj[sel] >> 10) & 0xFFF)
            si = np.clip(np.searchsorted(starts, tg), 0, len(starts) - 1)
            fi = own[ia[sel]]
            good = (starts[si] == tg) & (own[j[sel]] == fi) & (at[j[sel]] == at[ia[sel]] + k)   # (one range's)
            for f, s in zip(fi[good].tolist(), si[good].tolist()):
                uses[f].add(s)
        # what makes a native rewrite harder, counted per function from its instructions
        masks = {
            "fp": (w & 0x0E000000) == 0x0E000000,                      # FP / SIMD data processing
            "sync": ((w & 0x3F000000) == 0x08000000) | ((w & 0x3B200C00) == 0x38200000)
                    | ((w & 0xFFFFF0DF) == 0xD503309F),                 # exclusives, acquire/release, LSE atomics, DMB/DSB
            "icall": (w & 0xFFFFFC1F) == 0xD63F0000,                   # BLR: virtual or pointer calls
            "calls": (w & 0xFC000000) == 0x94000000,                   # BL
            "svc": (w & 0xFFE0001F) == 0xD4000001,
            "fpctl": (w & 0xFFDFFFC0) == 0xD51B4400,                   # MRS/MSR FPCR, FPSR
        }
        term.append(pc[ends_run(w) | ((w & 0xFF000010) == 0x54000000) | ((w & 0x7C000000) == 0x34000000)])
        for k, mk_ in masks.items():
            feat[k] += np.bincount(own[mk_], minlength=N)[:N]
        bl = np.unique(at, return_index=True)[1]   # (a call in code two functions share is one place)
        bl = bl[masks["calls"][bl]]
        imm = w[bl] & 0x3FFFFFF
        tg = pc[bl] + 4 * np.where(imm & (1 << 25), imm - (1 << 26), imm)
        ti = np.clip(np.searchsorted(fa, tg), 0, N - 1)
        feat["callers"] += np.bincount(ti[fa[ti] == tg], minlength=N)[:N]
        del w, pc, own, at, masks
    del b
    nuse = collections.Counter(s for ss in uses.values() for s in ss)
    for f, ss in uses.items():
        strs = [texts[s] for s in ss]
        for s in ss:  # __PRETTY_FUNCTION__ text is the function's own name, unless an inlined helper's (used widely)
            if nuse[s] <= 2 and "::" in texts[s] and "(" in texts[s] and len(texts[s]) < 300 and f not in name:
                name[f] = texts[s]
        for s in strs:
            if ("/" in s or "\\" in s) and re.search(r"\.(cpp|c|cc)\b", s):  # headers are inlined anywhere
                lib[f] = lib[f] or lib_of(s)
        if ksrc[f]:
            continue
        score = collections.Counter()
        for s in strs:
            low = s.lower()
            wgt = 3 if ("/" in s or "\\" in s or "::" in s) else 1
            for k, r in KW:
                if r.search(low):
                    score[k] += wgt
        if score:
            best = max(score.values())
            k = next(k for k, _ in KW if score[k] == best)
            kind[f] = KINDS.index(k)
            ksrc[f] = 1

    # ---- Longshot main: sites, SDK entry hooks, HLE hooks ----
    status = {}  # function index -> {status, dev, pr, switch, note, src}

    def mark(i, rec):
        old = status.get(i)
        if old and old["status"] == "done" and rec["status"] != "done":
            return
        if old and old.get("note") and rec.get("note") and old["status"] == rec["status"]:
            rec = dict(rec, note=old["note"] + "; " + rec["note"])
        status[i] = rec

    prof = lzma.decompress(git_show("assets/profiles/guest.profile.xz", binary=True)).decode()
    pb = re.search(r"build ([0-9a-f]+)", prof.split("\n", 1)[0])
    if not pb or pb.group(1).ljust(64, "0") != build.ljust(64, "0"):   # (ids of 20 or 32 bytes, zero-padded)
        gaps.append("the play profile was recorded on another game build than this work folder's: CPU work is off")
    sites = tomllib.loads(git_show("game/sites/sites.toml"))
    main_sites = {}
    for s in sites.get("site", []) + sites.get("location", []):
        bd = next((v for k, v in s.get("builds", {}).items() if build.startswith(k.lower())), {})
        if "fn" not in bd:
            continue
        i = fn_of(int(bd["fn"][2:], 16))
        if i is None:
            gaps.append(f"main site {s['name']}: {bd['fn']} is no lifted function")
            continue
        main_sites[s["name"]] = (i, bd, s.get("doc", ""))
        name.setdefault(i, s["name"])
        k = SITE_KIND.get(s["name"].split(".")[0])
        if k is not None and ksrc[i] != 1:
            kind[i] = k
            ksrc[i] = 1

    def part(bd):
        return f"+0x{bd['offset']:x}..+0x{bd['to']:x}" if "to" in bd else ("whole" if "offset" not in bd else f"at +0x{bd['offset']:x}")

    native = dict(MAIN_SITES)
    try:
        cloth = engine_sites(git_show(CLOTH_RS))
    except RuntimeError:   # (a --ref without the crate)
        cloth = []
    if not cloth:
        gaps.append(f"no cloth kernels read from {CLOTH_RS}: the cloth's rewrites on main are not marked")
    native.update(dict.fromkeys(cloth, CLOTH))
    for sn, (i, bd, _) in main_sites.items():
        if sn in native and "within" not in bd:
            sw, dev, pr = native[sn]
            mark(i, {"status": "done", "dev": dev, "pr": pr, "switch": sw, "note": f"site {sn} ({part(bd)})", "src": "main sites.toml"})
    for h in img.get("hooks", []):
        i = fn_of(h["addr"])
        if i is None:
            continue
        sym = h["sym"]
        if "_ZN2nn2os" in sym and SYNC_RE.search(sym):
            mark(i, {"status": "done", "dev": SYNC_FAST[1], "pr": SYNC_FAST[2], "switch": SYNC_FAST[0], "note": "HLE nn::os sync (host Rust)", "src": "image.json hooks"})
        else:
            mark(i, {"status": "done", "dev": "HLE", "switch": "HLE", "note": "SDK import answered by host/ (HLE)", "src": "image.json hooks"})
    exports = img["exports"]
    for line in git_show_grep(r"^ENTRY_HOOK_SYM"):
        m = re.match(r"ENTRY_HOOK_SYM(?:_FROM|_AT)?\((\w+)", line)
        if m and m.group(1) in exports and (i := fn_of(exports[m.group(1)])) is not None:
            mark(i, {"status": "done", "dev": "main", "switch": "ENTRY_HOOK_SYM", "note": f"host/nn_libc.c entry hook {m.group(1)}", "src": "main host C"})
    nh = sum(1 for h in img.get("hooks", []) if fn_of(h["addr"]) is None)
    gaps.append(f"{nh} of {len(img.get('hooks', []))} HLE'd SDK imports are not lifted at all (no entry in functions.txt): not on the map")

    # ---- forge: open native PRs ----
    prs_file = CACHE / "prs.json"
    prs_cached = prs_file.exists()   # (pull requests read before into this output folder, open or since closed)
    prs = json.loads(prs_file.read_text()) if prs_cached else {}
    forge_read = not a.no_forge
    if a.no_forge and not prs_cached:
        print("update_map: --no-forge and no pull requests read before into this output folder: the map has none", file=sys.stderr)
        gaps.append("no pull requests: built with --no-forge, and none were read before into this output folder's cache")
    if forge_read:
        try:
            nums, stale = set(), []   # (older diffs go once the whole read has worked: the fallback still reads them)
            for q in PR_QUERIES:
                for line in forge("search", "--limit", "0", q).splitlines():
                    m = re.match(r"#(\d+)\s+PR\s+(open|wip)\s+(\S+)\s+(.*)", line)
                    if m and re.search(r"native", m.group(4), re.I):
                        nums.add(int(m.group(1)))
            for n in prs:
                if prs[n]["open"] and int(n) not in nums:   # (closed since the last read: merged, or given up)
                    prs[n]["merged"] = json.loads(forge("pr", "view", n, "--json")).get("state") == "merged"
                prs[n]["open"] = False
            for n in sorted(nums):
                v = json.loads(forge("pr", "view", str(n), "--json"))
                sha = v["head"]["sha"]
                dfile = CACHE / f"pr{n}-{sha[:12]}.diff"
                if not dfile.exists():
                    outside(dfile)
                    dfile.write_text(forge("pr", "diff", str(n)), encoding="utf-8")
                    stale += [old for old in CACHE.glob(f"pr{n}-*.diff") if old != dfile]
                prs[str(n)] = {"n": n, "title": v["title"], "author": v["author"], "state": "wip" if v.get("wip") else v["state"],
                               "head": sha, "open": True, "diff": dfile.name, "body": v.get("body") or ""}
            prs_file.write_text(json.dumps(prs, indent=1))
            for old in stale:
                old.unlink()
        except RuntimeError as e:   # (the forge unreachable or the sign-in out: the pull requests read last time)
            prs = json.loads(prs_file.read_text()) if prs_file.exists() else {}
            forge_read = False
            gaps.append("the forge could not be read, so the pull requests are the ones read last time: " + str(e)[-200:])
    by_fn = collections.defaultdict(list)  # function -> [(pr, target)]
    for key in sorted(prs, key=int):
        p = prs[key]
        dfile = CACHE / p.get("diff", f"pr{p['n']}-{p.get('head', '')[:12]}.diff")
        if dfile.is_file():
            p["targets"] = pr_targets(dfile.read_text(encoding="utf-8"), p.get("body", ""), build)
        p.setdefault("targets", [])
        for t in p["targets"]:
            x = exports.get(t["sym"]) if t.get("sym") else int(t["fn"][2:], 16)
            i = fn_of(x) if x else None
            if i is None:
                gaps.append(f"#{p['n']}: {t.get('sym') or t['fn']} maps to no lifted function")
                continue
            if not p["open"]:
                # closed since: merged work shows on main as its site
                if p.get("merged") and t.get("site") and t["site"] in main_sites:
                    if not replaces(main_sites[t["site"]][2]):   # (a probe or an adjustment the pull request added beside its kernels)
                        continue
                    mark(main_sites[t["site"]][0], {"status": "done", "dev": p["author"], "pr": p["n"], "note": f"site {t['site']} (merged)", "src": "main sites.toml + PR"})
                continue
            by_fn[i].append((p, t))
    for i, lst in by_fn.items():
        p, t = lst[0]  # the lowest number: a stacked PR's diff repeats the ones under it
        also = sorted({q["n"] for q, _ in lst if q["n"] != p["n"]})
        hows = {x["how"] for q, x in lst if q is p}
        wired = sorted(h for h in hows if h.startswith(("site ", "SDK entry hook")))
        note = ("wired: " + ", ".join(wired)) if wired else ("kernel kept unwired" if "described, unwired" in hows else "named in the PR's description")
        sw = next((x.get("switch") for q, x in lst if q is p and x.get("switch")), None)
        mark(i, {"status": "pr", "dev": p["author"], "pr": p["n"], "switch": sw, "note": note
                 + (f"; also in #{', #'.join(map(str, also))}" if also else ""), "src": "forge PR"})
    # ---- claims.json overrides ----
    try:
        claims = json.loads(claims_file.read_text(encoding="utf-8") or "{}")
        for key, c in claims.items():
            if not key.startswith("_"):
                ends = [int(x.strip().removeprefix("f_").removeprefix("0x"), 16) for x in key.split("-")]
                assert len(ends) <= 2 and isinstance(c, dict) and isinstance(c.get("pr", 0), int), key
                assert c.get("status") in ("done", "pr", "claimed", "target", "unclaimed"), f"{key}: status"
                assert all(isinstance(c.get(k, ""), str) for k in ("dev", "switch", "note")), f"{key}: dev, switch, note"
    except (ValueError, AssertionError, AttributeError) as e:
        sys.exit(f"update_map: {claims_file}: {e}: keys are f_<hex> or f_<hex>-f_<hex>, values objects with a status "
                 "(done, pr, claimed, target or unclaimed), pr a number, dev, switch and note text")
    nclaims = 0
    manual = set()   # (functions a hand-written claim settles: --add-targets leaves them alone)
    for key, c in claims.items():
        if key.startswith("_"):
            continue
        nclaims += 1
        ends = [int(x.strip().removeprefix("f_").removeprefix("0x"), 16) for x in key.split("-")]
        if len(ends) == 1:
            idx = [fn_of(ends[0])]
        else:
            lo, hi = bisect.bisect_left(addr, ends[0]), bisect.bisect_left(addr, ends[1])
            idx = list(range(lo, hi))
        for i in idx:
            if i is None:
                gaps.append(f"claims.json {key}: no lifted function")
                continue
            if c["status"] != "target":
                manual.add(i)
            if c.get("status") == "unclaimed":
                status.pop(i, None)
            elif c.get("status") == "target" and status.get(i, {}).get("status", "target") != "target":
                gaps.append(f"claims.json {key}: a target, but the map has it as {status[i]['status']}: left so")
            else:
                status[i] = {**status.get(i, {}), **c, "src": "claims.json"}

    counts = collections.Counter(s.get("pr") for s in status.values() if s["status"] == "pr")
    for p in prs.values():
        p["funcs"] = counts.get(p["n"], 0)
        if p["open"] and not p["funcs"]:
            gaps.append(f"#{p['n']} ({p['author']}): " + ("every function it names is credited elsewhere (a lower PR it is stacked on, or claims.json)" if p["targets"]
                        else "open, title says native, no game function found in its diff or description"))

    # ---- neighbours fill kind and library (functions of one source file sit together) ----
    def fill(vals, known, unknown_val, max_gap):
        idx = [i for i in range(N) if known(i)]
        for a_, b_ in zip(idx, idx[1:]):
            if 1 < b_ - a_ <= max_gap and vals[a_] == vals[b_] and modi[a_] == modi[b_]:
                for j in range(a_ + 1, b_):
                    if vals[j] == unknown_val:
                        yield j, vals[a_]
    unk = KINDS.index("unknown")
    for j, v in list(fill(lib, lambda i: lib[i] is not None, None, 3000)):
        lib[j] = v
    for i in range(N):  # a library says what its unnamed functions do
        if ksrc[i] != 1 and lib[i] in LIB_KIND:
            kind[i] = KINDS.index(LIB_KIND[lib[i]])
            ksrc[i] = 2
    for j, v in list(fill(kind, lambda i: ksrc[i] == 1, unk, 400)):
        kind[j] = v
        ksrc[j] = 2
    sdk = [m[0] for m in mods].index("sdk") if "sdk" in [m[0] for m in mods] else -1
    for i in range(N):  # the SDK is system libraries: its unnamed rest is OS/system, guessed
        if kind[i] == unk and modi[i] == sdk:
            kind[i] = KINDS.index("OS/system")
            ksrc[i] = 2
    for i in range(N):
        if lib[i] is None:
            lib[i] = mods[modi[i]][0] if mods[modi[i]][0] != "main" else "game (unattributed)"

    # ---- CPU layer: the guest profile's block counts x block lengths (dynamic instructions, estimated) ----
    blocks = collections.defaultdict(list)
    cur = None
    for line in prof.splitlines():
        if line.startswith("b "):
            _, x, c = line.split()
            blocks[cur].append((int(x, 16), int(c)))
        elif line.startswith("f "):
            cur = int(line.split()[1], 16)
    cpu, lost = cpu_work(fa, blocks, np.unique(np.concatenate(term)), runs)
    # (each block that ran counted once: the part of a function's code that runs)
    ran = cpu_work(fa, {e: [(x, int(c > 0)) for x, c in bl] for e, bl in blocks.items()}, np.unique(np.concatenate(term)), runs)[0]
    part = np.minimum(ran / np.maximum(ninsn, 1), 1)
    if lost:
        gaps.append(f"{lost} of the play profile's {sum(map(len, blocks.values()))} blocks are in no code of their function here "
                    "(an ExeFS mod's change, or another game build): their CPU work is left out")
    prof_head = prof.split("\n", 1)[0]
    del prof, blocks

    # ---- rewrite risk: a heuristic 0-100 from the instruction features (README: "Rewrite risk") ----
    risk = risk_of(ninsn, feat)

    # ---- --add-targets: the busiest open functions a rewrite can start on, into claims.json ----
    if a.add_targets is not None:   # (replaces the targets listed before: the list is the N busiest as of this run)
        for k in [k for k, c in claims.items() if not k.startswith("_") and c.get("status") == "target"]:
            del claims[k]
        for i in [i for i, s_ in status.items() if s_["status"] == "target"]:
            del status[i]
        rank = [i for i in np.argsort(-cpu, kind="stable").tolist() if i not in status and i not in manual and risk[i] < 50 and cpu[i] > 0]
        tot = cpu.sum()
        for i in rank[:a.add_targets]:
            note = (f"next target: {100 * cpu[i] / tot:.2f} % of CPU work, risk {risk[i]}, {KINDS[kind[i]]}"
                    + (f", {name[i][:80]}" if i in name else ""))
            claims[f"f_{addr[i]:08x}"] = status[i] = {"status": "target", "note": note}
            status[i] = dict(status[i], src="claims.json")
        claims_file.write_text(json.dumps(claims, indent=2) + "\n", encoding="utf-8")
        nclaims = sum(1 for k in claims if not k.startswith("_"))

    # ---- code sizes: the lift's compiled code of each function, and the native code of the ones rewritten in a build ----
    comp, rew = code_sizes(a.maps or W / "build", fn_of)
    whole = {i: comp.get(i, 0) + rew.get(i, 0) for i in {*comp, *rew}}   # (what the build that ran has of each function)
    if a.rewrite_maps:
        rew = code_sizes(a.rewrite_maps, fn_of)[1]
        if not rew:
            gaps.append(f"--rewrite-maps {a.rewrite_maps}: no native rewrite (lift_direct_<entry>.o) in its maps")
    if not comp:
        gaps.append("no linker map of the game (--maps): the Code sizes view has no compiled sizes")

    # ---- measured: sampled runs, by function, thread and layer ----
    smp = read_samples(a.samples, a.maps or W / "build", a.readobj, fn_of, gaps, part=part, whole=whole) if a.samples else None
    if a.memory and not smp:
        sys.exit("update_map: --memory goes with --samples")
    if smp:
        mem = [m for r in ([a.memory] if a.memory else a.samples) if (m := memory(r))]
        if a.memory and not mem:
            sys.exit(f"update_map: no memory figures in {a.memory}: no memory.json, no \"vk: budget:\", \"vk: memory:\" or \"mem:\" line in its "
                     "game.log and no window_memory in its load.json")
        smp["mem"] = max(mem, key=lambda m: (bool(m["map"]), bool(m["gpu"])), default=None)   # (the first of those that say most)

    # ---- write ----
    libs = sorted(set(lib))
    li = {x: k for k, x in enumerate(libs)}
    out = {
        "meta": {"made": time.strftime("%Y-%m-%d %H:%M"), "base": W.parent.name if W.name == "work" else W.name, "main": run(["git", "-C", str(GIT), "rev-parse", "--short=9", REF]).strip(),
                 "functions": N, "profile": prof_head + " (assets/profiles/guest.profile.xz: block counts x block lengths)", "work": str(W),
                 "forge": "searched " + ", ".join(PR_QUERIES) if forge_read else "not read (the last read's pull requests)" if prs_cached
                 else "not read (none read before)", "claims": nclaims, "gaps": gaps},
        "modules": [m[0] for m in mods], "kinds": KINDS, "libs": libs, "units": list(units),
        "addr": [f"{x:08x}" for x in addr], "size": [4 * n for n in ninsn], "module": modi.tolist(), "kind": kind.tolist(),
        "ksrc": ksrc.tolist(), "lib": [li[x] for x in lib], "unit": unit, "cpu": cpu.tolist(),
        "risk": risk.tolist(), **{f"f_{k}": feat[k].tolist() for k in FEATS},
        "name": {str(i): n for i, n in name.items()},
        "status": {str(i): s for i, s in status.items()},
        "prs": [{k: p[k] for k in ("n", "title", "author", "state", "funcs")} for p in sorted(prs.values(), key=lambda p: p["n"]) if p["open"]],
        "samples": smp,
    }
    if comp:
        out["csize"] = [comp.get(i, 0) for i in range(N)]
        out["rsize"] = {str(i): b for i, b in rew.items()}
        out["meta"]["sizes"] = {"compiled": str(a.maps or W / "build"), "rewritten": str(a.rewrite_maps or a.maps or W / "build")}
    write(out, OUT, time.time() - t0)


LIFTED_SYM = re.compile(r"f_([0-9a-f]{8,16})(?:__s\d+)?(?:\.\w+)*")   # (a lifted function's body, wrapped body, mod's body or split piece)
DIRECT_OBJ = re.compile(r"lift_direct_([0-9a-f]{8,16})\.o")   # (a function rewritten natively in place of its lifted body)


def code_rows(p):
    """(the map's load base, [(address, symbol, object, bytes)]) of a linker map's code (.text, a COFF map's section 0001):
    each symbol up to the next of its section, alignment padding included; the last of an ELF map's .text up to the
    section's end, a COFF map's last left out (the map has no end for it: the gap to the next section is not its code)"""
    from profiling import symbols as psym
    base, rows = psym.read_map(p)
    return base, [(x, sym, obj, nxt[0] - x) for (x, sym, obj, sec), nxt in zip(rows, rows[1:])
                  if sec in ("0001", ".text") and not sym.startswith("[") and nxt[3] == sec   # ([module .plt]: an ELF section)
                  and (not nxt[1].startswith("[") or nxt[1].endswith(" end]"))]


def code_sizes(maps, fn_of):
    """From a build's linker map, the first that has lifted code ({}, {} without one; an older build's may lie beside it):
    {function: bytes} of each lifted function's compiled code (all its bodies and cold parts), and of each function
    rewritten natively in that build (all code of its lift_direct_<entry>.o), each symbol's size as code_rows has it"""
    comp, rew = collections.Counter(), collections.Counter()
    for mp in ("longshot-game.map", "game.so.map", "longshot.map"):   # (the last: an older build's name)
        p = Path(maps) / mp
        if not p.exists():
            continue
        for x, sym, obj, n in code_rows(p)[1]:
            if (d := DIRECT_OBJ.fullmatch(obj)) and (i := fn_of(int(d.group(1), 16))) is not None:
                rew[i] += n
            elif m := LIFTED_SYM.fullmatch(sym):
                h = m.group(1)
                if fn_of(int(h, 16)) is None and len(h) == 9 and h[0] == "1":   # (f_1<entry>: the wrapped body)
                    h = h[1:]
                if (i := fn_of(int(h, 16))) is not None:
                    comp[i] += n
        if comp:   # (rewrites alone: the lifted code is linked apart, in game.so)
            break
    return dict(comp), dict(rew)


def outside(f):
    """f, links followed, is not in this checkout (what the map writes is made from the game), else stop"""
    if (GIT.resolve() / ".git").exists() and GIT.resolve() in [f.resolve(), *f.resolve().parents]:
        sys.exit(f"update_map: {f} is inside the checkout {GIT}: what it writes is made from the game and stays "
                 "out of it; give --out a folder elsewhere")


# A layer: the top level of a sampled frame's category (scripts/profiling/cpu_categories.py), with the host's NVN bridge
# counted in the NVN-to-Vulkan layer it feeds
LINE, PAGE = 64, 4096   # bytes: a cache line, a memory page
LAYERS = {"game": "the game's own code (lifted)", "render": "NVN to Vulkan: the host's NVN bridge and the renderer that "
          "replays the game's NVN calls (gpu/vk)", "os": "the emulated Horizon OS (host/): sync, threads, memory, services",
          "runtime": "lifted code's runtime: indirect calls, atomics and marks, float helpers, polls",
          "driver": "the GPU driver", "system": "the system's libraries (wake, sync, heap, clock)", "crt": "the C runtime "
          "(memcpy and others)", "tooling": "profilers and diagnostics", "external": "other modules",
          "unclassified": "our code no category rule matches"}


def layer_of(cat):
    return "render" if cat == "os/nvn-bridge" else cat.split("/")[0]


POOLS = ("ModuleSystemWorker", "BaseProcExecutor", "NavMeshCAStepDepWorker")


def read_samples(runs, maps, readobj, fn_of, gaps, top=8, part=None, whole=None):
    """Sampled runs (perf.py's reader and categories): per function, thread, layer and category, % of one core
    (samples / sampling instants, all runs together); a sample whose leaf waits in a system call is off the CPU. part: of
    each function on the map, how much of its code ran in the play profile"""
    from profiling import cpu as pcpu, samples as psamples, symbols as psym
    if not (Path(maps) / "longshot-game.map").exists():
        sys.exit(f"update_map: no longshot-game.map in {maps}: give --maps the maps of the build that ran")
    names = pcpu.Names(str(maps), readobj or shutil.which("llvm-readobj"), game_detail=True)

    def gaddr(key):   # the guest address (hex) of a lifted function's symbol: f_<address>, its wrapped body f_1<entry>,
        # a mod's switched-off body f_<entry>__s<n>, a split piece f_<entry>.<part> (.cold.<n>); None for any other symbol
        m = re.fullmatch(r"f_([0-9a-f]{8,16})(?:__s\d+)?(?:\.\w+)*", key)
        if not m:
            return None
        h = m.group(1)
        if fn_of(int(h, 16)) is None and len(h) == 9 and h[0] == "1":
            h = h[1:]
        return h if fn_of(int(h, 16)) is not None else None

    def gidx(key):   # the function's index on the map, -1 if none
        h = gaddr(key)
        return -1 if h is None else fn_of(int(h, 16))

    places, ext = {}, {}

    def extent(mod):   # {offset in the module: bytes} of its code's symbols (code_rows), from the map its names are from
        if mod not in ext:
            base, rows = code_rows(names.paths[mod]) if mod in names.paths else (None, [])
            base, e = pcpu.image_base(names.paths.get(mod, ""), base, mod), {}   # (as Names' own offsets)
            ext[mod] = e
            for x, _, _, n in rows:
                e[x - base] = max(e.get(x - base, 0), n)   # (of symbols at one address, the one up to the next)
        return ext[mod]

    def place(frame):   # a frame's module, code address, and the compiled body it is in (start, size; None outside our modules)
        if (p := places.get(frame)) is None:
            mod, _, off = frame.rpartition("+")
            try:
                a = int(off, 16)
            except ValueError:
                a = None
            body = None
            if a is not None and mod in pcpu.OUR_MODULES and mod in names.syms:
                starts = names.syms[mod][0]
                i = bisect.bisect_right(starts, a)
                if i and (n := extent(mod).get(starts[i - 1])) and a < starts[i - 1] + n:   # (not past its section's code)
                    body = (starts[i - 1], n)
            p = places[frame] = (mod, a, body)
        return p

    def canon(key):   # (every body of a function under its name, so the lists count them together)
        h = gaddr(key)
        return key if h is None else "f_" + h
    inst, rates = 0, []
    cat, catfn, fn = collections.Counter(), collections.defaultdict(collections.Counter), collections.Counter()
    t_all, t_cpu = collections.Counter(), collections.Counter()
    t_lay, t_fn, t_game, t_wait = (collections.defaultdict(collections.Counter) for _ in range(4))
    gpus, per_run, width, wsum = [], [], collections.Counter(), collections.Counter()
    t_code, bodies = collections.defaultdict(lambda: collections.defaultdict(set)), collections.defaultdict(dict)
    for run in runs:
        path = pcpu.run_files(run) if Path(run).is_dir() else run
        if not path:
            sys.exit(f"update_map: {run} has no all.txt (HOS_SAMPLE_ALL)")
        seen, seg, t0s, ev = set(), 0, [], []
        # (a row's threads, a pool's workers numbered or named alike: as many as are sampled in one instant, the most of any)
        cur, at, rw = None, collections.Counter(), collections.Counter()
        for line in psamples.lines(path):
            if (o := psamples.origin(line)) is not None:   # (each resume starts the sampler's ms again)
                seg += 1
                t0s.append(o)
                continue
            r = psamples.parse(line)
            if not r:
                continue
            ms, thread, frames = r
            if (seg, ms) != cur:
                rw |= at
                cur, at = (seg, ms), collections.Counter()
            seen.add((seg, ms))   # (an instant even when every stack in it is empty)
            if thread.startswith(POOLS):
                thread = re.sub(r"\d+$", "N", thread)   # (as perf.py: one row for each pool of workers)
            at[thread] += 1
            named = [names.of(f) for f in frames.split(";") if f]
            if not named:
                continue
            t_all[thread] += 1
            leaf = named[0]
            if names.blocked(leaf, named):   # (where it waits: the SDK entry or our function, and the game function that called it)
                t_wait[thread][pcpu.wait_key(named)] += 1
                continue
            key, c = canon(leaf[0]), leaf[3]
            ev.append((seg, ms, thread, layer_of(c), key))
            t_cpu[thread] += 1
            cat[c] += 1
            catfn[c][key] += 1
            t_lay[thread][layer_of(c)] += 1
            t_fn[thread][(key, c)] += 1
            mod, a, body = place(next(f for f in frames.split(";") if f))
            if a is not None:
                t_code[thread][(key, c)].add((mod, a // LINE))
                if body:
                    bodies[(key, c)][(mod, body[0])] = body[1]
            if (i := gidx(key)) >= 0:
                fn[i] += 1
                t_game[thread][i] += 1
        rw |= at   # (the run's last instant)
        inst += len(seen)
        for t, w in rw.items():   # (a pool's threads over the instants: runs with more workers or fewer weigh by their length)
            wsum[t] += w * len(seen)
        # (the measured window's frame rate fits the samples only when the sampler ran in that window alone)
        win = Path(run) / "sample-window.json" if Path(run).is_dir() else None
        fps = pcpu.window_of(run)[0] if win and win.exists() and json.loads(win.read_text(encoding="utf-8")).get("cut_ok") else None
        rates.append((len(seen), fps))
        if fps and (g := pcpu.log_stats(run).get("gpu_ms")):   # (the renderer's own GPU time a frame, from the run's log,
            gpus.append((g, g * fps / 1000))                     # and its share of that run's own frame)
        width |= rw
        if Path(run).is_dir() and (f := per_frame(run, t0s, seen, ev, rw)):
            per_run.append(f)
    if not inst:
        sys.exit("update_map: --samples: no samples in " + ", ".join(runs))
    pc = lambda n: round(100 * n / inst, 4)
    if cat["unclassified"] + cat["external"] > 0.2 * (sum(cat.values()) or 1):
        gaps.append("many sampled frames are unnamed: are --maps the maps of the build that ran?")
    unnamed = sorted(m for m, (a, _) in names.syms.items() if names.system.search(m) and not a)
    if unnamed:
        gaps.append(f"frames in {', '.join(unnamed)} were not named (no llvm-readobj: --readobj): a thread waiting in one is "
                    "counted as on the CPU")
    # (the frame rate over all runs: frames / time, each run's time its instants; none unless every run has one)
    fps = round(sum(n * f for n, f in rates) / inst, 2) if all(f for _, f in rates) else None
    # (C++ and Rust names shown demangled, without their parameters: llvm-cxxfilt beside --readobj, else symbols.demangler())
    shown = sorted({k for c in catfn.values() for k, _ in c.most_common(top)}
                   | {k for f in t_fn.values() for (k, _), _ in f.most_common(top)}
                   | {w.split(" from ")[0] for f in t_wait.values() for w, _ in f.most_common(4) if w.startswith(("_Z", "_R"))}
                   | {k for f in per_run for k in f["keys"]})
    ro = shutil.which(readobj) if readobj else None   # (--readobj llvm-readobj: the one on PATH; none if it isn't found)
    side = next((str(p) for e in ("", ".exe") if ro and (p := Path(ro).absolute().parent / ("llvm-cxxfilt" + e)).is_file()
                 and os.access(p, os.X_OK)), None)

    def demangled(shown, taken=()):   # {mangled name: its label, none of them one in taken}
        mangled = [k for k in shown if k.startswith(("_Z", "_R"))]
        tool = (side or psym.demangler()) if mangled else None
        if not tool:
            return {}
        try:   # (the names from a file, so a demangler that stops reading can't block the write past the timeout)
            with tempfile.TemporaryFile() as f:
                f.write(("\n".join(mangled) + "\n").encode("utf-8"))
                f.seek(0)
                out = subprocess.run([tool], stdin=f, capture_output=True, timeout=120).stdout.decode("utf-8", "replace").splitlines()
        except (OSError, subprocess.SubprocessError):
            return {}
        if len(out) != len(mangled):
            return {}
        full = dict(zip(mangled, out))
        plain = [k for k in shown if k not in full] + list(taken)
        short = collections.Counter([psym.bare(d) for d in out] + plain)
        # (an overload keeps its parameters when another shown name has the same short form)
        nice = {m: psym.bare(d) if short[psym.bare(d)] == 1 else d for m, d in full.items()}
        # (still one label for two symbols, e.g. D0/D1 destructors, or one already shown under it: mangled)
        same = collections.Counter(list(nice.values()) + plain)
        return {m: n if same[n] == 1 else m for m, n in nice.items()}
    nice = demangled(shown)
    # (the hot code's many more functions after them: a function in another list keeps the label it has there)
    nice.update(demangled(sorted({k for f in t_code.values() for k, _ in f} - set(shown)), [nice.get(k, k) for k in shown]))
    lab = lambda k: nice.get(k, k)
    wlab = lambda w: " from ".join([lab(w.split(" from ")[0])] + w.split(" from ")[1:])
    nof = {t: width[t] or 1 for t in t_all}
    threads = [{"name": t, "pool": t.startswith(POOLS) or nof[t] > 1, "n": nof[t], "w": round(wsum[t] / inst, 3) or 1, "serial": t in pcpu.SERIAL, "cpu": pc(t_cpu[t]),
                "busy": round(100 * t_cpu[t] / n, 1), "lay": {k: pc(m) for k, m in t_lay[t].most_common()},
                "top": [[lab(k), c, pc(m), gidx(k)] for (k, c), m in t_fn[t].most_common(top)],
                "waits": [[wlab(w), round(100 * m / n, 4)] for w, m in t_wait[t].most_common()],
                "fns": {str(i): pc(m) for i, m in t_game[t].items()}}
               for t, n in sorted(t_all.items(), key=lambda tn: (-t_cpu[tn[0]], tn[0]))]
    gpu_ms = round(statistics.median(g for g, _ in gpus), 2) if gpus else None
    gpu_share = round(statistics.median(s for _, s in gpus), 4) if gpus else None
    for f in per_run:
        f["keys"] = [[lab(k), gidx(k)] for k in f["keys"]]
    return {"runs": [Path(r).name for r in runs], "fps": fps, "instants": inst, "layers": LAYERS, "gpu_ms": gpu_ms,
            "gpu_share": gpu_share, "limit": limit_of(fps, gpu_ms, threads, gpu_share),
            "cats": [[c, layer_of(c), pc(n), [[lab(k), pc(m), gidx(k)] for k, m in catfn[c].most_common(top)]] for c, n in cat.most_common()],
            "fn": {str(i): pc(n) for i, n in fn.items()}, "threads": threads, "frames": per_run,
            "hot": hot_code(t_code, t_fn, bodies, pc, lab, gidx, part, whole),
            "specs": specs(runs[0]) if Path(runs[0]).is_dir() else {}}


def hot_code(t_code, t_fn, bodies, pc, lab, gidx, part=None, whole=None):
    """How much code runs, per thread (and all of them together, under None) and function. Of each function sampled: its
    compiled code (all of a game function's, by whole; else the bodies the samples landed in), and the bytes of that
    which run. For a game function that is an estimate, the share of its instructions that ran in the play
    profile (part); for any other, whose blocks nothing counts, only the cache lines the samples landed in, a small part
    of it. A thread has the sums, its sampled lines and the memory pages those are in (the game's alone too)"""
    every, time_ = collections.defaultdict(set), collections.Counter()
    for t, fns in t_code.items():
        for k, at in fns.items():
            every[k] |= at
        time_.update(t_fn[t])
    keys = sorted(every, key=lambda k: (-len(every[k]), k))
    num = {k: j for j, k in enumerate(keys)}
    size = {k: max(sum(bodies[k].values()), (whole or {}).get(gidx(k[0]), 0)) for k in keys}
    profiled = lambda k: round(size[k] * float(part[gidx(k[0])])) if part is not None and gidx(k[0]) >= 0 else 0
    est = lambda k, at: max(LINE * len(at), profiled(k))
    ran = {k: est(k, every[k]) for k in keys}
    prof = {k: est(k, ()) for k in keys}   # (the play profile's estimate alone: a thread's own lines raise it)

    def runs(fns):   # (a function the play profile estimates: its own estimate; the others' lines together, a shared one once. More
        # samples never lower it. A line estimated functions share counts once for each of them whose sampled lines are more
        # than its estimate: three 16-byte functions sampled in one line give 192 bytes)
        return (sum(est(k, v) for k, v in fns.items() if profiled(k))
                + LINE * len(set().union(*(v for k, v in fns.items() if not profiled(k)))))
    mine = lambda k: layer_of(k[1]) == "game" or gidx(k[0]) >= 0 or bool(GAME_FN.search(lab(k[0])))   # (shareable's game row)

    def row(t, fns, time_):
        at = set().union(*fns.values())
        game = set().union(*(v for k, v in fns.items() if mine(k)))   # (the game's lines: those of shareable's game row)
        pages = lambda x: len({(m, a * LINE // PAGE) for m, a in x})
        return [t, len(at), pages(at), len(game), pages(game),
                [[num[k], len(v), pc(time_[k])] for k, v in sorted(fns.items(), key=lambda kv: (-len(kv[1]), num[kv[0]]))],
                runs(fns), sum(size[k] for k in fns), runs({k: v for k, v in fns.items() if mine(k)})]
    return {"fns": [[lab(k), c, gidx(k), size[(k, c)] or None, ran[(k, c)], prof[(k, c)]] for k, c in keys],
            "threads": [row(None, every, time_)] + [row(t, t_code[t], t_fn[t]) for t in sorted(t_code, key=lambda t: (-sum(t_fn[t].values()), t))]}


def demo_hot(rng, th, addr):
    """Made-up hot code for a demo run's threads"""
    layers = {}
    rows = {t["name"]: {**{(f"f_{addr[int(i)]:08x}", "game/lifted"): v for i, v in t["fns"].items()},
                        **{(k, c): v for k, c, v, i in t["top"] if i < 0}} for t in th}
    a2i = {f"f_{x:08x}": i for i, x in enumerate(addr.tolist())}
    for k in sorted({k for r in rows.values() for k in r}):
        at = int(rng.integers(0, 1 << 20))
        layers[k] = [("demo", at + int(x)) for x in rng.choice(900, int(rng.integers(2, 160)), replace=False)]
    code = {t: {k: set(layers[k]) for k in r} for t, r in rows.items()}
    return hot_code(code, {t: collections.Counter(r) for t, r in rows.items()}, {k: {0: 900 * LINE} for k in layers},
                    lambda v: round(float(v), 4), lambda k: k, lambda k: a2i.get(k, -1), rng.uniform(0.1, 0.9, len(addr)))


def demo_frames(rng, run, th, game, a2i, n=1200):
    """Made-up frames of a demo run: about 10 ms each at 200 samples a second, with a slow frame now and then, where the
    main thread runs longer and a made-up function shows up that a typical frame lacks"""
    slow = set(int(x) for x in rng.choice(np.arange(20, n), 9, replace=False))
    ms = [round(float(10.4 + rng.normal(0, 0.35) + (rng.uniform(14, 30) if k in slow else 0)), 2) for k in range(n)]
    inst = [int(rng.poisson(x / 5)) for x in ms]
    keys = game + ["demo_shader_compile", "demo_replay_submit", "demo_os_wait"]
    thr, lay, fns = [], collections.defaultdict(lambda: [0] * n), []
    for t in th:
        m = 2 if t["name"].endswith("N") else 1
        c = [int(rng.binomial(inst[k] * m, min(1.0, t["busy"] / 100 + (0.4 if k in slow and t["name"] == "Main thread" else 0))))
             for k in range(n)]
        thr.append([t["name"], m, c])
        for k in range(n):
            lay[max(t["lay"], key=t["lay"].get)][k] += c[k]
    for k in range(n):
        f = collections.Counter(int(x) for x in rng.choice(len(keys) - 3, 6))
        f[len(keys) - 2] += 2
        if k in slow:
            f[len(keys) - 3] += int(inst[k] * 0.4)
        fns.append([[j, c] for j, c in f.most_common(16)])
    end = list(itertools.accumulate(ms))
    return {"run": run, "end": [round(e, 2) for e in end], "ms": ms, "inst": inst, "threads": thr, "lay": dict(lay),
            "keys": [[k, a2i.get(k, -1)] for k in keys], "fns": fns}


def per_frame(run, t0s, seen, ev, width):
    """Each presented frame of a run: its end (ms from the first one) and length, the sampling instants in it, and the
    samples on the CPU in it by thread, layer and function. A sample is in the frame whose present
    returned next after it: the sampler's "# t0_ns" and presents.csv are the same clock (QPC ns)."""
    from profiling import cpu as pcpu
    ends = [e for e, _ in pcpu.presents(run)]
    if not ends or not t0s:
        return None
    at = lambda sg, ms: t0s[sg - 1] + int(float(ms) * 1e6) if sg >= 1 else None
    ts = sorted(t for t in (at(sg, ms) for sg, ms in seen) if t is not None)
    if not ts:
        return None
    by_seg = collections.defaultdict(list)   # (each stretch the sampler ran: a resume starts a new one, and a frame in a
    for sg, ms in seen:                       # pause has no samples)
        if sg >= 1:
            by_seg[sg].append(at(sg, ms))
    spans = [(min(v), max(v)) for v in by_seg.values()]
    kept = [k for k in range(1, len(ends)) if any(lo <= ends[k - 1] and ends[k] <= hi for lo, hi in spans)]
    if not kept:
        return None
    n, first = len(kept), kept[0]
    pos = {k: j for j, k in enumerate(kept)}
    fidx = lambda t: pos.get(bisect.bisect_left(ends, t), -1)
    inst = [0] * n
    for t in ts:
        if (k := fidx(t)) >= 0:
            inst[k] += 1
    thr, lay, fns = collections.defaultdict(lambda: [0] * n), collections.defaultdict(lambda: [0] * n), [collections.Counter() for _ in range(n)]
    for sg, ms, thread, layer, key in ev:
        if (t := at(sg, ms)) is not None and (k := fidx(t)) >= 0:
            thr[thread][k] += 1
            lay[layer][k] += 1
            fns[k][key] += 1
    busy = sum(inst) or 1
    keep = sorted((t for t in thr if sum(thr[t]) >= 0.01 * busy), key=lambda t: -sum(thr[t]))   # (threads busy 1 % or more)
    keys = sorted({k for c in fns for k in c})
    ki = {k: j for j, k in enumerate(keys)}
    base = ends[first - 1]
    return {"run": Path(run).name, "end": [round((ends[k] - base) / 1e6, 2) for k in kept],
            "ms": [round((ends[k] - ends[k - 1]) / 1e6, 2) for k in kept], "inst": inst,
            "threads": [[t, width.get(t) or 1, thr[t]] for t in keep], "lay": dict(lay), "keys": keys,
            "fns": [[[ki[k], c] for k, c in f.most_common()] for f in fns]}


# What the Memory view says of each part. The renderer's pools: docs/dev/reference/architecture.md, "The budget line"
POOL_HINT = {
    "textures": "the game's textures and the images it draws into", "sparse textures": "textures only partly in memory",
    "textures in RAM": "textures the graphics card had no room for", "target pool": "images it no longer draws into, kept for the next of the same shape",
    "dead images": "released, the GPU not done with them yet", "dead buffers": "released, the GPU not done with them yet",
    "reaper": "released, being freed", "other images": "the upscaler's and frame generation's images, and the like",
    "other buffers": "recorded commands, the table of the game's pages, mesh buffers and the like",
    "blocks free": "free space inside blocks already taken from the driver", "mirrors": "copies of the game's buffers on the graphics card",
    "shadows": "a second copy of what the GPU writes back", "staging": "uploads on their way to the GPU",
    "captures": "copies of the game's pages as they were at a submit", "capture spares": "buffers for such copies, kept for the next",
    "capture staging spares": "buffers for such copies, kept for the next", "capture table": "the list of the copied pages",
    "imports": "the game's own memory the GPU reads in place: not memory on top", "retired imports": "the same, no longer used, not given back yet",
    "retired records": "notes on the same", "others": "pools under 1 MB each",
    # the process's kinds of memory (MAP_GROUPS)
    "guest": "what the game itself uses, as on the console: its program, its heap and the pages it maps",
    "code": "the compiled game, Longshot and every library in the process, with their data",
    "heap": "what Longshot's and the libraries' own code (the graphics driver's too) allocates with malloc and new",
    "gpu": "what the graphics driver has mapped into the process to fill or read. Some of it is on the card itself: a part is in the graphics memory below too, and the parts here can add up to more than the total above",
    "direct": "taken from the system in whole blocks, past the C heap, by Longshot, the driver or a library: who took one isn't recorded",
    "stacks": "one for each thread", "files": "files the process has mapped, such as shader caches: the system can drop them and read them again",
    "shared": "shared with the driver, the window system or another process"}
MAP_GROUPS = {"guest": "The game itself", "code": "Programs and libraries", "heap": "C and C++ heap", "gpu": "Mapped for the graphics card", "direct": "Other memory taken in blocks",
              "stacks": "Thread stacks", "files": "Files read through memory", "shared": "Shared with the system or the driver"}
# How the renderer's pools and the process's RAM go together (README.md says the same)
RAM_NOTE = {"linux": "On Linux the process's RAM leaves the graphics driver's buffers out, and nearly all the renderer's pools are such buffers: they "
                     "come on top of it. Already in it are only imports and retired imports (the game's own memory) and capture staging spares, "
                     "capture table and retired records (Longshot's own).",
            "windows": "On Windows the process's memory has the imports in it (the game's own memory), and of the driver's buffers those mapped into "
                       "the process (Mapped for the graphics card), which Windows' own working set leaves out. Buffers that are not mapped are left "
                       "out, and one that is mapped can be on the card itself: the process and the pools overlap, so don't add them up."}


EDGE = "the game's or the host's, not known"   # (memory_map.py's row of what it can't place)
SYS_KEYS = ("rss_mb", "avail_mb", "window_s")   # (load.json's window_memory, as scripts/perf.py report writes it)


def memory(run):
    """The Memory view's figures of one run, MB, each None when the run doesn't have it, or None when it has none: the renderer's
    pools (its log's last "vk: budget:" line, each with its highest over the run), the process's totals, what memory_map.py saw
    of the whole process (memory.json) and, where load.json has it (window_memory), the system's memory and swap over the window;
    and that run's own PC and settings"""
    from memtour import BUDGET_LINE
    from profiling import cpu as pcpu
    f = Path(run)
    if not f.is_dir():
        return None
    log = pcpu.read_text(str(f / "game.log"))
    lines = [m for line in log.splitlines() if "vk: budget: VRAM" in line and (m := BUDGET_LINE.search(line))]

    def pools(g):   # [[pool, MB now, MB at most in the run]]
        each = [{k: int(v) for k, v in re.findall(r"([A-Za-z][A-Za-z ]*) (\d+)(?=, |$)", m[g])} for m in lines]
        return [[k, each[-1].get(k, 0), max(e.get(k, 0) for e in each)] for k in dict.fromkeys((*each[-1], *(k for e in each for k in e)))]
    last = lambda pat: [int(x) for x in m[-1].groups()] if (m := list(re.finditer(pat, log))) else None
    out = {"run": f.name, "specs": specs(run), "groups": MAP_GROUPS, "hints": POOL_HINT, "gpu": None, "ram": None, "map": None, "sys": None,
           "proc": last(r"vk: memory: working set (\d+) MB \(peak (\d+)\), private (\d+) MB"),
           "game": last(r"mem: the game's mapped pages (\d+) MB \(peak \d+\); heap (\d+) MB"),
           "own": "an integrated GPU" not in log and "integrated GPU texture budget" not in log}   # (the graphics card has memory of its own)
    heap = last(r"\bheap:? (\d+) MB(?: at 0x1000000000\b|; the console)")   # (said as the game sets it, and by the line above: the last one holds)
    if out["game"] and heap:
        out["game"][1] = heap[0]
    if lines:
        m = lines[-1]
        out["gpu"] = {"allowed": int(m[2]), "used": int(m[3]), "left": None if m[4] is None else int(m[4]), "rows": pools(5)}   # (left: below 0 when the pools count more than the driver)
        out["ram"] = {"sum": int(m[6]), "rows": pools(8)}
    if (f / "memory.json").exists():
        out["map"] = mapped(json.loads((f / "memory.json").read_text(encoding="utf-8")), heap and heap[0])
    try:
        w = json.loads((f / "load.json").read_text(encoding="utf-8")).get("window_memory")
        out["sys"] = {k: float(w[k]) for k in SYS_KEYS if w.get(k) is not None} or None if w else None
    except (OSError, ValueError):
        pass
    system = out["map"]["system"] if out["map"] else "windows" if "report: os Windows" in log else None
    if out["map"]:
        out["specs"].setdefault("os", system.capitalize())   # (a run with no log, or an older one's)
    out["note"] = RAM_NOTE.get(system) or " ".join(RAM_NOTE.values())
    return out if lines or out["map"] or out["proc"] or out["game"] or out["sys"] else None


def mapped(m, heap):
    """memory.json's rows for the view: [[group, name, MB held, MB in RAM]], the guest's 2 MB blocks by the part of the game's
    address space they are in (heap: the size of the game's heap by its log, MB)"""
    HEAP = 0x1000000000 >> 21   # (host/hos.h HOS_HEAP_BASE, in blocks; below it the system area, the program and its data)
    end = HEAP + (heap + 1) // 2 if heap is not None else None
    c = collections.defaultdict(lambda: [0, 0])
    for b, h, r in m["guest"]:
        k = "the program and its data" if b < HEAP else "memory above the program" if end is None else "its heap" if b < end else "pages it maps itself"
        c[("guest", k)][0] += h
        c[("guest", k)][1] += r
    for g, n, h, r in m["rows"]:
        c[(g, n)][0] += h
        c[(g, n)][1] += r
    rows, parts = collections.defaultdict(lambda: [0, 0]), collections.Counter(g for g, _ in c)
    for (g, n), v in c.items():   # (the small ones of a group in one row)
        k = (g, n if v[0] >= 8 << 20 or g == "guest" or n == EDGE or parts[g] == 1 else "smaller ones")
        rows[k][0] += v[0]
        rows[k][1] += v[1]
    mb = lambda b: round(b / (1 << 20), 1)
    return {"system": m["system"], "rows": sorted(([g, n, mb(h), mb(r)] for (g, n), (h, r) in rows.items()), key=lambda x: -x[2])}


def specs(run):
    """The PC and settings of a run, for a report shared with others: hardware, driver, OS, version and settings;
    no paths, user names or anything from the game. Only what the run itself says: the PC making the map can be another."""
    from profiling import cpu as pcpu
    log, out = pcpu.read_text(str(Path(run) / "game.log")), {}
    for k, pat in (("gpu", r"vk: device \d+: (.+?), Vulkan"), ("driver", r"vk: driver: (.+)"),
                   ("ram_mb", r"boot: (\d+) MB of memory,"), ("cores", r"reserved core selection: (\d+ cores, \d+ logical)"),
                   ("cpu", r"report: cpu (.+?)(?:, \d+ GB)?$"), ("os", r"report: os (.+)$")):
        if m := re.search(pat, log, re.M):
            out[k] = m.group(1).strip()
    m = pcpu.machine(str(run))
    out.update({k: m[k] for k in ("version", "switches", "menu", "options") if m.get(k)})
    if m.get("gpu"):   # (the device the renderer chose, with its driver; the first enumerated is another on a hybrid PC)
        out["gpu"] = m["gpu"].split(", Vulkan")[0]
    return {k: v for k, v in out.items() if v}


SATURATED = 90   # (busy % at which a thread is taken to be the limit: it has no time left to do more each frame)


def occ(t):
    """How much of the window a thread was on the CPU, % (a pool's: per thread alive, on average; a thread that was there
    for a part of the window only: of the whole window)"""
    return round(t["cpu"] / max(t.get("w") or t.get("n") or 1, 1), 1)


def limit_of(fps, gpu_ms, threads, gpu_share=None):
    """What the numbers say of the frame's limit: the GPU near all of a frame, else a thread or pool with no time left,
    else none. Busy is occupancy: it shows who has no time left, not which job the frame waits for, so only a thread
    every frame passes through (serial) is said to set the frame time. gpu_share: the GPU's time over the frame of the
    run that measured it (runs at different frame rates are not mixed)."""
    frame = 1000 / fps if fps else None
    share = gpu_share if gpu_share is not None else gpu_ms / frame if frame and gpu_ms else None
    gpu = f"The GPU takes {gpu_ms:.1f} ms, {100 * share:.0f} % of a frame. " if share is not None else ""
    cap = "A frame rate cap, if one was set, can pace the frame instead."
    if share is not None and share > 0.8:
        return {"kind": "gpu", "thread": None, "text": gpu + "That is close to all of it: the GPU is the likely limit. " + cap}
    # (on the CPU over the whole window, not over the samples a thread was seen in: one seen twice, running both times,
    # is not the limit)
    maybe = ("If the frame waits for its work, that likely limits it; the samples don't show whether it does. A thread "
             "that works in the background can be full without holding up a frame.")
    one = [t for t in threads if not t["pool"]]
    full = [t for t in one if occ(t) >= SATURATED]   # (one on every frame's path first)
    if full:
        top = max(full, key=lambda t: (t["serial"], occ(t), t["name"]))
        return {"kind": "thread" if top["serial"] else "full", "thread": top["name"], "text": gpu + f"{top['name']} is on the CPU "
                f"{occ(top)} % of the time: it has no time left. " + ("Every frame passes through it, so its own work "
                "likely sets the frame time. " + cap if top["serial"] else maybe)}
    pool = max((t for t in threads if t["pool"]), key=lambda t: (occ(t), t["name"]), default=None)
    if pool and occ(pool) >= SATURATED:
        return {"kind": "full", "thread": pool["name"], "text": gpu + f"The {pool['n']} threads of {pool['name']} are on "
                f"the CPU {occ(pool)} % of the time on average: the pool has no time left. " + maybe}
    top = max(threads, key=lambda t: (occ(t), t["name"]), default=None)
    waits = "; ".join(f"{t['name']} runs {occ(t)} % of the time and waits most in {t['waits'][0][0]} ({t['waits'][0][1]:.1f} %)"
                      for t in threads if t["serial"] and t["waits"])
    return {"kind": "none", "thread": top["name"] if top else None, "text": gpu + "No thread is saturated" +
            (f": the busiest is {top['name']}, on the CPU {occ(top)} % of the time" + (" (per thread)" if top["pool"] else "") if top else "") +
            (f". {waits}" if waits else "") + ". These samples don't show what paces the frame: it can be a frame rate cap, "
            "the hand-offs between threads, or a wait for something outside them. Where the frame path's threads wait, and "
            "the settings the run logged, are the places to look."}


def read_runs(index, image, addr, ninsn, code):
    """Each function's instructions as the lift found them, in runs of consecutive addresses: the arrays (function, first
    address, end), by function, then address; and how many functions the index has otherwise or not at all, each taken for
    one run from its entry, up to the next function or its .text's end (code: the .texts; none outside them). functions.txt has an entry and a count only;
    the runs are in the game's code index (scripts/re.py index), which must be made from this image (the SHA-256 of image.json and image.bin)."""
    db = sqlite3.connect(index)
    try:
        meta = dict(db.execute("SELECT key, value FROM meta"))
        known = {e: (n, runs) for e, n, runs in db.execute("SELECT entry, insns, runs FROM functions")}
    finally:
        db.close()
    if meta.get("image_sha256") != image:
        raise ValueError(f"{index} was made from another image (another game build, other ExeFS mods or HLE), from given facts or by an older re.py")
    odd = {e: f"{e:x}-{min(e + 4 * n, *addr[i + 1:i + 2], next((hi for lo, hi in code if lo <= e < hi), e)):x}"
           for i, (e, n) in enumerate(zip(addr, ninsn)) if known.get(e, (None,))[0] != n}
    rows = [(i, *(int(x, 16) for x in r.split("-"))) for i, e in enumerate(addr) for r in (odd.get(e) or known[e][1]).split(",") if r]
    return tuple(np.array(rows, dtype=np.int64).reshape(-1, 3).T), len(odd)


def code_of(runs, base, size):
    """The instructions of a .text's functions: (function, word index in the .text) of each, by function, then address. An
    instruction two functions share (a common tail) is there for each."""
    of, lo, hi = (x[(runs[1] >= base) & (runs[1] < base + size)] for x in runs)
    n = (hi - lo) // 4
    return np.repeat(of, n), np.repeat((lo - base) // 4 - (np.cumsum(n) - n), n) + np.arange(n.sum())


def ends_run(w):
    """Whether control never falls through a word (or each of an array): B, BR, RET, their authenticated forms, ERET, UDF and
    the exception instructions but SVC (BRK, HLT, ...)"""
    return ((w & 0xFC000000 == 0x14000000) | (w & 0xFE200000 == 0xD6000000) | (w & 0xFFFF0000 == 0)
            | ((w & 0xFF000000 == 0xD4000000) & (w & 0xFFE0001F != 0xD4000001)))


def cpu_work(fa, blocks, term, runs):
    """Each function's executed instructions: the profile's blocks (by their function's entry: [(address, runs)]) times
    their lengths. The profile says whose a block is; it ends at its first branch (term: every branch's address, sorted),
    its function's next block listed or the end of the function's run it is in (read_runs). With it, how many blocks ran that
    are in no run of their function, so count nothing."""
    cpu, (of, lo, hi), lost = np.zeros(len(fa), dtype=np.int64), runs, 0
    entry, term = np.append(fa, INF), np.append(term + 4, INF)   # (term: the address after each branch)
    for e, bl in blocks.items():
        i = int(np.searchsorted(fa, e))
        if entry[i] != e:
            lost += len(bl)
            continue
        x, c = np.array(sorted(bl), dtype=np.int64).T
        a, b = np.searchsorted(of, [i, i + 1])
        end = np.append(0, hi[a:b])[np.searchsorted(lo[a:b], x, side="right")]   # (0: before its first run)
        lost += int((end <= x).sum())
        end = np.minimum(np.minimum(term[np.searchsorted(term, x, side="right")], end), np.append(x[1:], INF))
        cpu[i] = (c * (np.maximum(end - x, 0) // 4)).sum()
    return cpu, lost


def risk_of(ninsn, feat):
    """0-100: how hard a function is to rewrite natively and match bit for bit, from its instruction features"""
    n = np.maximum(np.array(ninsn), 1)
    risk = (np.clip(10 * np.log10(n / 20), 0, 30)                      # size: more to match bit for bit
            + np.minimum(20, 40 * feat["fp"] / n)                         # float share: rounding, FMA, NaN rules
            + 10 * (feat["fpctl"] > 0)                                   # reads or sets FPCR/FPSR
            + 20 * (feat["sync"] > 0)                                    # atomics, barriers: thread ordering
            + np.minimum(15, 5 * np.sqrt(feat["icall"]))                 # virtual calls back into lifted code
            + np.minimum(10, 2 * np.sqrt(feat["calls"]))                 # calls out: glue or more to port
            + 15 * (feat["svc"] > 0))                                    # system calls
    return np.clip(np.rint(risk), 0, 100).astype(np.int64)


DEMO_SPECS = {"cpu": "Demo CPU (made up)", "cores": "8 cores, 16 logical", "gpu": "Demo GPU (made up)", "ram_mb": "32768", "os": "Demo OS"}


def demo_memory():
    """A made-up run's memory"""
    return {"run": "demo-run-1", "specs": DEMO_SPECS, "note": RAM_NOTE["windows"], "groups": MAP_GROUPS, "hints": POOL_HINT, "own": True, "proc": [7400, 7600, 9800], "game": [2000, 5000], "sys": {"rss_mb": 7300.0, "avail_mb": 18000.0, "window_s": 45.0},
            "gpu": {"allowed": 11000, "used": 4100, "left": 500, "rows": [["textures", 2300, 2500], ["mirrors", 700, 700], ["blocks free", 260, 400],
                    ["staging", 130, 180], ["target pool", 110, 300], ["other buffers", 100, 100]]},
            "ram": {"sum": 1700, "rows": [["imports", 1200, 1300], ["capture spares", 360, 400], ["captures", 120, 200], ["others", 20, 20]]},
            "map": {"system": "windows", "rows": [["guest", "its heap", 3900.0, 3100.0], ["guest", "pages it maps itself", 2000.0, 1700.0],
                    ["direct", "blocks of 16 to 256 MB each", 1500.0, 700.0], ["heap", "small blocks", 1100.0, 900.0], ["code", "demo-game.exe", 420.0, 400.0],
                    ["heap", "large blocks (about 1 MB and more)", 400.0, 250.0], ["guest", "the program and its data", 160.0, 120.0], ["gpu", "buffers and images mapped by its driver", 900.0, 300.0],
                    ["shared", "shared memory with no file", 150.0, 120.0], ["files", "demo_cache.bin", 90.0, 90.0], ["stacks", "thread stacks", 80.0, 20.0]]}}


def demo(n=24000, seed=7):
    """Made-up data of map.json's shape: no game, build or forge involved (pictures, tests)"""
    rng = np.random.default_rng(seed)
    nk = len(KINDS)
    units = [f"demo_unit_{u:02d}.c" for u in range(60)]
    unit = np.sort(rng.integers(0, len(units), n))
    ukind = rng.choice(nk, len(units), p=np.r_[np.full(nk - 1, 0.6 / (nk - 1)), 0.4])   # each unit mostly one kind
    kind = np.where(rng.random(n) < 0.8, ukind[unit], rng.integers(0, nk, n))
    ninsn = np.maximum(4, rng.lognormal(4.0, 1.3, n).astype(np.int64))
    addr = 0x10004000 + 4 * np.r_[0, np.cumsum(ninsn)[:-1]]
    hot = rng.random(n) < 0.08
    cpu = np.where(hot, rng.lognormal(7, 1.7, n).astype(np.int64), 0) + np.where(rng.random(n) < 0.3, rng.integers(1, 50, n), 0)
    feat = {"fp": (ninsn * rng.beta(0.6, 3, n)).astype(np.int64), "sync": (rng.random(n) < 0.12) * rng.integers(1, 6, n),
            "icall": rng.poisson(1.5, n), "calls": rng.poisson(ninsn / 25), "svc": (rng.random(n) < 0.002).astype(np.int64),
            "fpctl": (rng.random(n) < 0.003).astype(np.int64), "callers": rng.poisson(3, n)}
    libs = ["game (unattributed)", "Demo engine", "Demo middleware", "sdk"]
    module = (rng.random(n) < 0.15).astype(np.int64)
    lib = np.where(module == 1, 3, rng.choice(3, n, p=[0.6, 0.25, 0.15]))
    ksrc = rng.choice(3, n, p=[0.4, 0.3, 0.3])
    name = {i: f"Demo::{KINDS[kind[i]].split('/')[0].title()}::Function{i}" for i in rng.choice(n, n // 10, replace=False).tolist()}
    order = np.argsort(-cpu, kind="stable").tolist()
    risk = risk_of(ninsn, feat)
    status, prs = {}, []
    for k, (st, dev, pr, cnt) in enumerate([("done", "dev-a", 90001, 6), ("pr", "dev-b", 90002, 8), ("pr", "dev-c", 90003, 3),
                                             ("claimed", "dev-d", None, 4)]):
        for i in order[2 + k * 9:2 + k * 9 + cnt]:
            status[i] = {"status": st, "dev": dev, "pr": pr, "switch": f"HOS_NATIVE_DEMO_{k}" if pr else None,
                         "note": "demo", "src": "demo"}
        if st == "pr":
            prs.append({"n": pr, "title": f"perf(native): demo rewrite {k}", "author": dev, "state": "open", "funcs": cnt})
    for i in [i for i in order if i not in status and risk[i] < 50][:10]:
        status[i] = {"status": "target", "note": "next target (demo)", "src": "demo"}
    csize = (4 * ninsn * rng.lognormal(1.2, 0.5, n)).astype(np.int64)   # (made-up compiled code: about 3.7 times the original)
    # made-up sampled runs: threads, layers and their categories, overhead functions with made-up names
    threads = [("Main thread", {"game": 55, "runtime": 12, "os": 18, "render": 6, "system": 4}),
               ("Renderer thread", {"render": 58, "driver": 22, "os": 6, "system": 2}),
               ("Worker poolN", {"game": 90, "runtime": 20, "os": 25, "crt": 5}),
               ("Presentation", {"render": 15, "driver": 12, "system": 8}),
               ("Audio", {"os": 14, "crt": 4}), ("Loader", {"os": 6, "crt": 3})]
    subs = {"game": ["game/lifted"], "render": ["render/replay-and-submit", "render/draw-translation", "render/memory-and-mirrors",
            "render/descriptors", "os/nvn-bridge"], "os": ["os/sync", "os/virtual-cores", "os/memory"],
            "runtime": ["runtime/indirect-calls", "runtime/atomics-and-marks", "runtime/float"], "driver": ["driver"],
            "system": ["system/sync", "system/wake"], "crt": ["crt"]}
    hotfn = [i for i in order if cpu[i] > 0][:400]
    cat, catfn, fnp, th = collections.Counter(), collections.defaultdict(collections.Counter), collections.Counter(), []
    for tn, lay in threads:
        tfn, tg = collections.Counter(), collections.Counter()
        for ly, pct in lay.items():
            share = rng.dirichlet(np.ones(len(subs[ly])) * 2) * pct
            for c, v in zip(subs[ly], share):
                cat[c] += v
                if ly == "game":
                    pick = rng.choice(hotfn, 60, replace=False)
                    for i, x in zip(pick.tolist(), rng.dirichlet(np.ones(60) * 0.4) * v):
                        tg[i] += x
                        fnp[i] += x
                        tfn[(f"f_{addr[i]:08x}", c)] += x
                        catfn[c][f"f_{addr[i]:08x}"] += x
                else:
                    for k, x in enumerate(rng.dirichlet(np.ones(4)) * v):
                        key = f"demo_{c.split('/')[-1].replace('-', '_')}_{k}"
                        tfn[(key, c)] += x
                        catfn[c][key] += x
        tot = float(sum(lay.values()))   # (sampled at every instant: busy is its share of a core, per thread of a pool)
        busy = round(tot / (2 if tn.endswith("N") else 1), 1)
        th.append({"name": tn, "pool": tn.endswith("N"), "n": 2 if tn.endswith("N") else 1, "serial": tn in ("Main thread", "Presentation"),
                   "cpu": tot, "busy": busy, "waits": [[f"demo_wait_{k} from demo_caller_{k}", round((100 - busy) * x, 1)]
                                                       for k, x in enumerate((0.6, 0.25, 0.1))] if busy < 100 else [],
                   "lay": {k: float(v) for k, v in sorted(lay.items(), key=lambda kv: -kv[1])},
                   "top": [[k, c, round(v, 4), -1] for (k, c), v in tfn.most_common(8)],
                   "fns": {str(i): round(v, 4) for i, v in tg.items()}})
    a2i = {f"f_{x:08x}": i for i, x in enumerate(addr.tolist())}
    for t in th:
        for r in t["top"]:
            r[3] = a2i.get(r[0], -1)
    samples = {"runs": ["demo-run-1", "demo-run-2", "demo-run-3"], "fps": 96.0, "instants": 6000, "layers": LAYERS,
               "gpu_ms": 4.6, "gpu_share": round(4.6 * 96 / 1000, 4), "limit": limit_of(96.0, 4.6, th),
               "cats": [[c, layer_of(c), round(v, 4), [[k, round(x, 4), a2i.get(k, -1)] for k, x in catfn[c].most_common(8)]] for c, v in cat.most_common()],
               "fn": {str(i): round(v, 4) for i, v in fnp.items()}, "threads": th,
               "frames": [demo_frames(rng, r, th, [f"f_{addr[i]:08x}" for i in hotfn[:30]], a2i) for r in ("demo-run-1", "demo-run-2")],
               "hot": demo_hot(np.random.default_rng(seed), th, addr), "mem": demo_memory(),
               "specs": DEMO_SPECS}
    return {"meta": {"made": time.strftime("%Y-%m-%d %H:%M"), "demo": True, "base": "demo", "main": "demo", "functions": n,
                     "profile": "made up (demo)", "forge": "not read (demo)", "claims": 0, "work": "none (demo)",
                     "gaps": ["Synthetic demo data: every function, name and number here is made up."],
                     "sizes": {"compiled": "demo", "rewritten": "demo"}},
            "modules": ["main", "sdk"], "kinds": KINDS, "libs": libs, "units": units,
            "addr": [f"{x:08x}" for x in addr.tolist()], "size": (4 * ninsn).tolist(), "module": module.tolist(),
            "kind": kind.tolist(), "ksrc": ksrc.tolist(), "lib": lib.tolist(), "unit": unit.tolist(), "cpu": cpu.tolist(),
            "risk": risk.tolist(), **{f"f_{k}": v.tolist() for k, v in feat.items()},
            "name": {str(i): v for i, v in name.items()}, "status": {str(i): v for i, v in status.items()}, "prs": prs,
            "samples": samples, "csize": csize.tolist(),
            "rsize": {str(i): int(csize[i] * rng.uniform(0.1, 0.5)) for i, s in status.items() if s["status"] in ("done", "pr")}}


GAME_FN = re.compile(r"(?:f_[0-9a-f]{8,16}|0x[0-9a-f]{4,16})\w*(?:\.\w+)*", re.I | re.A)   # (a lifted function's symbol, in any of its bodies, or an address)
ADDR_TAIL = re.compile(r"_[0-9a-f]{8,16}(?![0-9a-z])", re.I | re.A)   # (a host label that ends in one: Thread_<address>, a kernel's <name>_<address>)
ADDR = re.compile(r"(?<![0-9a-z])(?:0{8})?8[0-9a-f]{7}(?![0-9a-z])", re.I | re.A)   # (one on its own: the game is loaded from 0x80000000)
GAME_ROW = "game code"


def pub(s):
    """A label without the game's functions and addresses in it (map.html's pub does the same to a note)"""
    return ADDR.sub(GAME_ROW, ADDR_TAIL.sub("", GAME_FN.sub(GAME_ROW, s)))


def shareable(S):
    """What *Export report* saves of the measured data, to send: like perf.py cpu's publishable report, with all lifted
    code as one row. No game function's address, name or own time is in it: only the local map has those."""
    def merged(rows):   # (labels that are one after pub: their values added up)
        c = collections.Counter()
        for k, v in rows:
            c[pub(k)] += v
        return [[k, round(v, 4)] for k, v in c.most_common()]

    def thread(t):
        top = [[pub(k), c, v, -1] for k, c, v, i in t["top"] if i < 0 and not GAME_FN.search(k) and not c.startswith("game")]
        if t["lay"].get("game"):
            top.append([GAME_ROW, "game/lifted", t["lay"]["game"], -1])
        return {**t, "name": pub(t["name"]), "top": sorted(top, key=lambda r: -r[2]), "waits": merged(t.get("waits", []))[:4], "fns": {}}

    def frames(F):
        labs = [GAME_ROW if i >= 0 else pub(k) for k, i in F["keys"]]
        keys = list(dict.fromkeys(labs))
        to = [keys.index(x) for x in labs]
        fns = []
        for f in F["fns"]:
            c = collections.Counter()
            for k, n in f:
                c[to[k]] += n
            fns.append([[k, n] for k, n in c.most_common()])
        return {**F, "run": pub(F["run"]), "threads": [[pub(t), *r] for t, *r in F["threads"]], "keys": [[k, -1] for k in keys], "fns": fns}
    cats = [[c, l, v, [[GAME_ROW, v, -1]] if l == "game" else [[k, x, -1] for k, x in merged(r[:2] for r in top)]]
            for c, l, v, top in S["cats"]]
    threads = [thread(t) for t in S["threads"]]

    def hot(H):   # (the game's functions as one row, its lines counted once; a name only the local map can tell is in it too)
        mine = [g >= 0 or bool(GAME_FN.search(k)) or layer_of(c) == "game" for k, c, g, *_ in H["fns"]]
        game = [sum(f[3] or 0 for f, m in zip(H["fns"], mine) if m), H["threads"][0][8]]   # (its code that runs: a shared line once)
        to, fns = {}, [[GAME_ROW, "game/lifted", -1, *game, game[1]]]   # (a game row's estimate: its code that runs)
        for j, (k, c, _, size, ran, *prof) in enumerate(H["fns"]):
            if not mine[j]:
                to[j] = len(fns)
                fns.append([pub(k), c, -1, size, ran, *prof[:1]])
        rows = []
        for t, n, p, gn, gp, fs, *sums, grun in H["threads"]:
            cpu = round(sum(v for j, _, v in fs if mine[j]), 4)
            lines = gn   # (the game row's lines: hot_code's own count, a shared line once)
            g = 0
            if lines and t is not None:   # (a thread's own game row: the sizes of its game functions alone)
                g = len(fns)
                fns.append([GAME_ROW, "game/lifted", -1, sum(H["fns"][j][3] or 0 for j, *_ in fs if mine[j]), grun, grun])
            rows.append([t and pub(t), n, p, gn, gp, ([[g, lines, cpu]] if lines else []) + [[to[j], m, v] for j, m, v in fs if not mine[j]], *sums])
        return {"fns": fns, "threads": rows}
    mem = S.get("mem")
    if mem and mem["map"]:   # (a file's name, a program's or library's too, is the sender's own: each kind of file as one row)
        win = mem["map"].get("system") == "windows"   # (memory_map.py's own labels; the blocks' sizes only on Windows: a Linux
        own = lambda n: n in ("memory with no name", "smaller ones", EDGE) or win and n.startswith("blocks ")   # [anon:<name>] is a program's)
        name = lambda g, n: ("all of it" if g in ("code", "files", "shared") else "named by a program" if g == "direct" and not own(n)
                             else pub(n))
        c = collections.defaultdict(lambda: [0.0, 0.0])
        for g, n, h, r in mem["map"]["rows"]:
            c[(g, name(g, n))][0] += h
            c[(g, name(g, n))][1] += r
        rows = [[g, n, round(h, 1), round(r, 1)] for (g, n), (h, r) in c.items()]
        mem = {**mem, "map": {**mem["map"], "rows": rows}}
    pc = lambda sp: {k: pub(str(v)) for k, v in sp.items()}
    return {**S, "mem": mem and {**mem, "run": pub(mem["run"]), "specs": pc(mem["specs"])}, "hot": hot(S["hot"]), "runs": [pub(r) for r in S["runs"]], "cats": cats, "fn": {}, "threads": threads, "frames": [frames(F) for F in S["frames"]],
            "limit": limit_of(S["fps"], S["gpu_ms"], threads, S["gpu_share"]),   # (its text names waits: from the merged ones)
            "specs": pc(S["specs"])}


def write(o, out, secs):
    """map.json, map.data.js (the same, for map.html opened from disk), map.html and REPORT.md into out"""
    if o.get("samples"):
        o["report"] = shareable(o["samples"])
    txt = json.dumps(o, separators=(",", ":"))
    (out / "map.json").write_text(txt, encoding="utf-8")
    (out / "map.data.js").write_text("window.MAP=" + txt + ";\n", encoding="utf-8")
    (out / "map.html").write_bytes((HERE / "map.html").read_bytes())
    rep = report(o)
    (out / "REPORT.md").write_text(rep, encoding="utf-8")
    print(rep.split("\n## Next targets")[0])
    print(f"({secs:.0f} s) wrote {out / 'map.html'} and {out / 'REPORT.md'}")


def report(o, top=30):
    """REPORT.md: the map as text, for agents and for reading without a browser"""
    m, size, cpu, st = o["meta"], o["size"], o["cpu"], o["status"]
    tot_b, tot_c = sum(size) or 1, sum(cpu) or 1
    pc = lambda c: f"{100 * c / tot_c:.2f} %"
    kb = lambda b: f"{b / 1e3:.1f} KB"
    lv = lambda r: "low" if r < 25 else "medium" if r < 50 else "high"
    fn = lambda i: "f_" + o["addr"][i]

    def why(i):
        n = max(size[i] // 4, 1)
        w = [f"{n} instructions"]
        if o["f_fp"][i] * 5 > n:
            w.append(f"{100 * o['f_fp'][i] // n} % float")
        if o["f_sync"][i]:
            w.append("atomics or barriers")
        if o["f_fpctl"][i]:
            w.append("FPCR/FPSR")
        if o["f_svc"][i]:
            w.append("system calls")
        if o["f_icall"][i]:
            w.append(f"{o['f_icall'][i]} indirect calls")
        if o["f_calls"][i]:
            w.append(f"{o['f_calls'][i]} calls out")
        return ", ".join(w)

    def table(head, rows):
        return "| " + " | ".join(head) + " |\n|" + "---|" * len(head) + "\n" + "".join("| " + " | ".join(map(str, r)) + " |\n" for r in rows)

    agg = collections.defaultdict(lambda: [0, 0, 0])
    for i in range(len(size)):
        s = st.get(str(i)) or {"status": "open"}
        k = "open" if s["status"] in ("target", "unclaimed") else s["status"]
        a = agg[(k, s.get("dev") or "", s.get("pr") or "")]
        a[0] += 1
        a[1] += size[i]
        a[2] += cpu[i]
    rows = sorted(agg.items(), key=lambda kv: (["done", "pr", "claimed", "open"].index(kv[0][0]), -kv[1][2]))
    rk, rc = collections.Counter(), collections.Counter()
    for r, c in zip(o["risk"], cpu):
        rk[lv(r)] += 1
        rc[lv(r)] += c
    nxt = sorted((i for i in range(len(size)) if (st.get(str(i)) or {"status": "target"})["status"] == "target"
                  and o["risk"][i] < 50 and cpu[i] > 0), key=lambda i: -cpu[i])[:top]
    kc = collections.Counter()
    for k, c in zip(o["kind"], cpu):
        kc[o["kinds"][k]] += c
    return ("# Native rewrite map: report\n\n"
            + ("**Synthetic demo data: every function, name and number here is made up.**\n\n" if m.get("demo") else
               "**Local only.** Function addresses, sizes and names here come from a build of the game: never commit, "
               "upload or post this file or the map.\n\n")
            + f"Made {m['made']} from the build in `{m['work']}` and Longshot {m['main']}: {m['functions']} lifted functions, "
            f"{tot_b / 1e6:.1f} MB of code. CPU work: {m['profile']}. Pull requests: forge {m['forge']}. "
            f"claims.json entries applied: {m['claims']}.\n\n"
            "## How to read it\n\n"
            "- **CPU work** is each function's share of the guest instructions the committed play profile executed "
            "(block counts times block lengths): an estimate of where lifted code spends time, not a timing.\n"
            "- **Status**: `done` is rewritten natively on main (a hook site, an SDK entry hook or an HLE'd import), `pr` "
            "is rewritten in an open pull request, `claimed` is someone's in claims.json, `open` is nobody's. A `target` "
            "in claims.json is a listed next target and still counts as open.\n"
            "- **Rewrite risk** (0-100, a heuristic from the instructions: size, float share, atomics, FPCR, system calls, "
            "indirect and outgoing calls): low under 25, medium under 50, high from 50.\n\n"
            "## Who has what\n\n"
            + table(["status", "who", "PR", "functions", "code", "CPU work"],
                    [(k[0], k[1], f"#{k[2]}" if k[2] else "", v[0], kb(v[1]), pc(v[2])) for k, v in rows])
            + "\n## Open pull requests\n\n"
            + table(["PR", "author", "title", "functions"], [(f"#{p['n']}", p["author"], p["title"], p["funcs"]) for p in o["prs"]])
            + "\n## Rewrite risk\n\n"
            + table(["level", "functions", "CPU work"], [(k, rk[k], pc(rc[k])) for k in ("low", "medium", "high")])
            + "\n## CPU work by what it does\n\n"
            + table(["kind", "CPU work"], [(k, pc(c)) for k, c in kc.most_common()])
            + f"\n## Next targets\n\nThe {len(nxt)} busiest functions nobody has, of low or medium rewrite risk; "
            "`listed` ones are in claims.json as targets.\n\n"
            + table(["function", "CPU work", "code", "risk", "why", "does", "where", "name", "listed"],
                    [(fn(i), pc(cpu[i]), kb(size[i]), o["risk"][i], why(i), o["kinds"][o["kind"][i]],
                      f"{o['modules'][o['module'][i]]}, {o['libs'][o['lib'][i]]}", (o["name"].get(str(i)) or "")[:70].replace("|", "/"),
                      "yes" if str(i) in st else "") for i in nxt])
            + code_sizes_md(o)
            + measured(o.get("samples"))
            + "\n## What the map can't see\n\n" + "".join(f"- {g}\n" for g in m["gaps"])
            + "\n## Update it, claim work\n\n"
            "- Regenerate: `python -I scripts/function_map/update_map.py` (`--no-forge` reuses the cached pull requests, "
            "`--work DIR` takes another build). Open `map.html` beside this file.\n"
            "- Claim a function, mark one done or list targets: edit `claims.json` beside this file (its `_help` says how; "
            "`--add-targets N` lists the N busiest open ones of low or medium risk), then run the update again.\n")


def code_sizes_md(o, top=20):
    """REPORT.md's Code sizes: the game's code (original), what the lift compiled it to, and the native rewrites"""
    if not o.get("csize"):
        return "\n## Code sizes\n\nNo linker map of the game (`--maps`): no compiled sizes.\n"
    size, comp, cpu = o["size"], o["csize"], o["cpu"]
    rew = {int(k): v for k, v in o["rsize"].items()}
    tot_c = sum(cpu) or 1
    kb = lambda b: f"{b / 1024:,.1f} KB"
    x = lambda a, b: f"{a / b:.2f}x" if b else "-"
    row = lambda r: "| " + " | ".join(map(str, r)) + " |\n"
    known = [i for i, c in enumerate(comp) if c]
    busy = [i for i in known if cpu[i] > 0]
    s = lambda v, ii: sum(v[i] for i in ii)
    by = collections.defaultdict(list)
    for i in known:
        by[o["kinds"][o["kind"][i]]].append(i)
    out = ["\n## Code sizes\n\nOriginal: the game's own code (AArch64, 4 bytes an instruction). Compiled: what the lift made of it in "
           f"the build of `{o['meta'].get('sizes', {}).get('compiled', '?')}` (every body and cold part, to the next symbol). "
           f"Of {len(known):,} functions with compiled code: {kb(s(size, known))} original, {kb(s(comp, known))} compiled "
           f"({x(s(comp, known), s(size, known))}). The {len(busy):,} with CPU work: {kb(s(size, busy))} original, "
           f"{kb(s(comp, busy))} compiled ({x(s(comp, busy), s(size, busy))}).\n\n"
           "| what it does | functions | original | compiled | compiled / original | CPU work |\n|---|---:|---:|---:|---:|---:|\n"]
    out += [row((k, len(ii), kb(s(size, ii)), kb(s(comp, ii)), x(s(comp, ii), s(size, ii)), f"{100 * s(cpu, ii) / tot_c:.2f} %"))
            for k, ii in sorted(by.items(), key=lambda kv: -s(comp, kv[1]))]
    out.append(f"\nThe {top} largest compiled functions with CPU work:\n\n| function | original | compiled | compiled / original | CPU work |\n|---|---:|---:|---:|---:|\n")
    out += [row((f"f_{o['addr'][i]}", kb(size[i]), kb(comp[i]), x(comp[i], size[i]), f"{100 * cpu[i] / tot_c:.3f} %"))
            for i in sorted(busy, key=lambda i: -comp[i])[:top]]
    if rew:
        both = [i for i in rew if comp[i]]   # (the ratio: only rewrites with a lifted body in --maps to compare with)
        out.append(f"\nRewritten natively (lift_direct_<entry>.o) in the build of `{o['meta']['sizes']['rewritten']}`: {len(rew)} functions, "
                   f"{kb(sum(rew.values()))} native; the {len(both)} with compiled lifted code: {kb(s(rew, both))} native for {kb(s(comp, both))} ({x(s(rew, both), s(comp, both))}).\n\n"
                   "| function | original | compiled | rewritten | rewritten / compiled | CPU work |\n|---|---:|---:|---:|---:|---:|\n")
        out += [row((f"f_{o['addr'][i]}", kb(size[i]), kb(comp[i]) if comp[i] else "-", kb(b), x(b, comp[i]), f"{100 * cpu[i] / tot_c:.3f} %"))
                for i, b in sorted(rew.items(), key=lambda kv: -cpu[kv[0]])]
    return "".join(out)


def memory_md(m):
    """REPORT.md's memory section"""
    if not m:
        return ""
    md = lambda x: str(x).replace("|", "/")
    out = [f"\n## Memory\n\nFrom {md(m['run'])}, MB."]
    if m["proc"]:
        out.append(f" The process: {m['proc'][0]} in RAM (at most {m['proc'][1]}), {m['proc'][2]} private.")
    if m["game"]:
        out.append(f" Inside the game: {m['game'][0]} of pages it maps itself, and a heap of up to {m['game'][1]}.")
    if m["sys"]:
        out.append(" Over the measured window, MB: " + ", ".join(f"{k.removesuffix('_mb').replace('_', ' ')} {v:g}" for k, v in m["sys"].items() if k != "window_s") + ".")
    if m["map"]:
        out.append("\n\n| what takes the process's memory | part | held | in RAM |\n|---|---|---:|---:|\n")
        out += [f"| {MAP_GROUPS.get(g, g)} | {md(n)} | {h:.0f} | {r:.0f} |\n" for g, n, h, r in m["map"]["rows"]]
    else:
        out.append("\n\nWhat else the process holds isn't known: this run has no memory.json (memory_map.py).\n")
    if m["gpu"]:
        g = m["gpu"]
        out.append(f"\nGraphics memory: {g['used']} of {g['allowed']} MB allowed{'' if m['own'] else ', a part of the same RAM'}. {m['note']}\n\n"
                   "| pool | memory | MB | at most | what it is |\n|---|---|---:|---:|---|\n")
        out += [f"| {k} | {w} | {v} | {p} | {POOL_HINT.get(k, '')} |\n" for w, rs in (("graphics", g["rows"]), ("system", m["ram"]["rows"])) for k, v, p in rs]
        if (g["left"] or 0) > 0:
            out.append(f"| not the renderer's pools | graphics | {g['left']} | | the driver's own, pipelines, the picture on screen |\n")
        elif g["left"]:
            out.append(f"\nThe graphics pools count {-g['left']} MB more than the driver does: the two counts don't agree.\n")
    else:
        out.append("\nWhat the renderer's pools hold isn't known: this run's log has no \"vk: budget:\" line.\n")
    return "".join(out)


def measured(S):
    """REPORT.md's sections from sampled runs: time by layer and category, then by thread"""
    if not S:
        return ("\n## Measured time\n\nNo sampled runs given: `--samples RUN...` adds the time by layer (game code, NVN to "
                "Vulkan, the HLE OS, the driver...) and by thread.\n")
    ms = lambda p: f"{p * 10 / S['fps']:.2f}" if S["fps"] else "-"
    lay = collections.Counter()
    for c, l, v, _ in S["cats"]:
        lay[l] += v
    tot = sum(lay.values()) or 1
    md = lambda x: str(x).replace("<", "&lt;").replace(">", "&gt;").replace("|", "/")
    out = [f"\n## Measured time: game code and the layers around it\n\n{len(S['runs'])} sampled runs ({', '.join(S['runs'])})"
           f"{', ' + str(S['fps']) + ' fps' if S['fps'] else ''}. % of one CPU core (several threads add up past "
           "100 %), ms of a frame; a sample is charged to the function it was in, and samples waiting in the system are left out. "
           + (f"Overhead (all but game code): {100 * (tot - lay['game']) / tot:.0f} % of the measured time." if lay else
              "No sample was on the CPU.")
           + "\n\n| layer | % of a core | ms a frame | what it is |\n|---|---:|---:|---|\n"]
    out += [f"| {l} | {v:.2f} | {ms(v)} | {S['layers'].get(l, '')} |\n" for l, v in lay.most_common()]
    out.append("\n| category | layer | % of a core | busiest functions (% of a core) |\n|---|---|---:|---|\n")
    out += [f"| {c} | {l} | {v:.2f} | {md(', '.join(f'{k} {x:.2f}' for k, x, _ in top[:4]))} |\n"
            for c, l, v, top in S["cats"] if v >= 0.1]
    lim = S.get("limit") or {}
    out.append("\n## What limits the frame\n\n" + md(lim.get("text", "")) + "\n\nRunning is the share of the window a thread was on the "
               f"CPU (a pool's: per thread, on average); at {SATURATED} % or more a thread is taken to be saturated.\n")
    out.append("\n## Measured time by thread\n\n| thread | % of a core | running | by layer | busiest functions | waits most in |\n"
               "|---|---:|---:|---|---|---|\n")
    out += [f"| {md(t['name'])}{' (a pool of ' + str(t['n']) + ', added up)' if t['pool'] else ''} | {t['cpu']:.2f} | {occ(t)} % | "
            f"{', '.join(f'{l} {v:.1f}' for l, v in t['lay'].items())} | {md(', '.join(f'{k} {v:.2f}' for k, _, v, _ in t['top'][:4]))} | "
            f"{md(', '.join(f'{w} {v:.1f}' for w, v in t.get('waits', [])[:2]))} |\n"
            for t in S["threads"]]
    H = S["hot"]
    pools = {t["name"]: t["n"] for t in S["threads"] if t["pool"]}
    kb = lambda n: f"{n / 1024:,.1f}"
    out.append("\n## Hot code\n\nOf the functions the samples landed in: their whole compiled code, and what of it runs. For a game function that "
               "is an estimate, the share of its instructions that ran in the play profile; for any other only the cache lines "
               "(64 bytes) the samples landed in, a floor. A function that ran but was never sampled is missing. The Steam Deck has 512 KB of L2 "
               "cache a core and 4 MB of L3 for all of them, for code and data together. This is not a count of cache misses: "
               "only the CPU's own counters tell those.\n\n"
               "| thread | runs KB | compiled KB | functions | sampled KB | in pages of 4 KB |\n|---|---:|---:|---:|---:|---:|\n")
    out += [f"| {md(t or 'all threads')}{f' (a pool of {pools[t]}, together)' if t in pools else ''} | {kb(ran)} | {kb(size)} | {len(fs)} | {kb(n * LINE)} | {p} |\n"
            for t, n, p, _, _, fs, ran, size, *_ in H["threads"][:16]]
    out.append("\n| function | runs KB | compiled KB | sampled KB | category | % of a core |\n|---|---:|---:|---:|---|---:|\n")
    for j, n, v in sorted(H["threads"][0][5], key=lambda r: -H["fns"][r[0]][4])[:40]:
        k, c, _, size, ran, *_ = H["fns"][j]
        out.append(f"| {md(k)} | {kb(ran)} | {kb(size) if size else '-'} | {kb(n * LINE)} | {c} | {v:.2f} |\n")
    out.append(memory_md(S.get("mem")))
    if S.get("frames"):
        out.append("\n## Frames\n\nEach presented frame of a run, its samples on the CPU by thread. Slow: over 1.5 times the median. "
                   "Grew: the thread whose share of the time on the CPU grew most in the slow frames, pooled.\n\n"
                   "| run | frames | median ms | p99 ms | worst ms | slow | grew in the slow frames |\n|---|---:|---:|---:|---:|---:|---|\n")
        for F in S["frames"]:
            v = sorted(F["ms"])
            med = statistics.median(v)
            slow = [k for k, x in enumerate(F["ms"]) if x > 1.5 * med]
            share = lambda ks, c, n: 100 * sum(c[k] for k in ks) / (sum(F["inst"][k] for k in ks) * n or 1)
            every = range(len(v))
            grew = max(((share(slow, c, n) - share(every, c, n), t) for t, n, c in F["threads"]), default=None) if slow else None
            out.append(f"| {md(F['run'])} | {len(v)} | {med:.2f} | {v[min(len(v) - 1, int(0.99 * len(v)))]:.2f} | {v[-1]:.2f} | {len(slow)} | "
                       + (f"{md(grew[1])} {grew[0]:+.0f} points" if grew and grew[0] >= 1 else "none") + " |\n")
    return "".join(out)


def git_show_grep(pattern):
    r = subprocess.run(["git", "-C", str(GIT), "grep", "-h", "-E", pattern, REF, "--", "host/*.c", "game/*.c"], capture_output=True)
    return r.stdout.decode(errors="replace").splitlines()


def pr_targets(diff, body, build):
    """The game functions a native PR rewrites: sites it adds, SDK entry hooks it adds, switches naming f_ addresses,
    and its description's table rows and bullets naming f_ addresses (kernels kept unwired have no site)."""
    out, cur_file, site, table, sub = [], "", None, None, None
    gone = {(m.group(1), f) for m in re.finditer(r"^-SW\((\w+).*$", diff, re.M)   # (a switch's row reworded: not new)
            for f in re.findall(r"f_8[0-9a-f]{7}", m.group(0))}
    for line in diff.splitlines():
        if line.startswith("+++ "):
            cur_file = line[6:]
            site = table = None
            continue
        if line.startswith("@@"):   # (a hunk: what came before is no longer the table it is in)
            site = table = sub = None
            continue
        if line.startswith(("-", "\\")) or not line:
            continue
        s, added = line[1:], line[0] == "+"
        if cur_file.endswith("sites.toml"):   # (the table and its name may be context lines)
            if m := re.match(r"\[\[(\w+)\]\]", s):
                table, site, sub = m.group(1), None, None
            elif m := re.match(r"\[(\w+)\.builds\.([0-9a-f]+)\]", s):   # (the [site.builds.<id>] form)
                table, sub = m.group(1), m.group(2)
            elif m := re.match(r'name = "([^"]+)"', s):
                site = m.group(1)
            elif not added or table == "location":
                continue
            elif m := re.match(r'builds\.([0-9a-f]+) = \{ fn = "(f_[0-9a-f]{8})"(.*)\}', s):
                if build.startswith(m.group(1)) and "within" not in m.group(3):
                    out.append({"fn": m.group(2), "site": site, "how": f"site {site or '(unnamed in the diff)'}"})
            elif sub and build.startswith(sub) and (m := re.match(r'fn = "(f_[0-9a-f]{8})"', s)):
                out.append({"fn": m.group(1), "site": site, "how": f"site {site or '(unnamed in the diff)'}"})
        elif not added:
            continue
        elif m := re.match(r"ENTRY_HOOK_SYM(?:_FROM|_AT)?\((\w+)\s*[,)]", s):
            if cur_file.endswith(".c") and "/tests/" not in "/" + cur_file:   # (the builder reads them from .c files)
                out.append({"sym": m.group(1), "how": f"SDK entry hook {m.group(1)}"})
        elif s.startswith("SW(") and (sw := re.match(r"SW\((\w+)", s)):
            for f in set(re.findall(r"f_8[0-9a-f]{7}", s)) - {f for w, f in gone if w == sw.group(1)}:
                out.append({"fn": f, "switch": sw.group(1), "how": f"switch {sw.group(1)}"})
    for line in body.splitlines():
        l = line.strip()
        if l.startswith(("|", "-", "*")) and (fs := re.findall(r"f_8[0-9a-f]{7}", l)):
            how = "described, unwired" if re.search(r"unwired|slower", l) else "described"
            for f in dict.fromkeys(fs):
                out.append({"fn": f, "how": how})
    sw = re.findall(r"^\+SW\((HOS_NATIVE_\w+)", diff, re.M)
    for t in out:
        t.setdefault("switch", sw[0] if len(set(sw)) == 1 else None)
    return out


if __name__ == "__main__":
    main()
