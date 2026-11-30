"""MkwVkHost's members (gpu/vk/vk_api.h) and host/rx_backend.c's vk_host, which fills it by position, and the other way
round MkwVkRenderer's members and the names gpu/vk/vk_replay.cpp's mkwvk_init sets, for the checks that pin where a
version's members are. Standard library only.

    sys.path.insert(0, str(Path(__file__).resolve().parent))   # (python -I leaves the check's own folder off the path)
    from vk_host_members import host_members, host_table, in_order, renderer_members, renderer_table

The rule the checks follow (vk_api.h's MKWVK_API_VERSION note): a version's members go in together, after the versions
before them, and the renderer reads one only with host->version at least its version; since version 54 each version's are
appended last. So a check names a version's members and the versions' that came right after it, and asks that they are
there together in that order (in_order), in MkwVkHost and in vk_host alike; never that they are last, which the next
version's members change. MkwVkRenderer follows the same rule; the renderer sets its members by name (t.member = ...),
so renderer_table is the set of names set, and a check asks that each of a version's members is in it.
"""
import re

__all__ = ["host_members", "host_table", "renderer_members", "renderer_table", "in_order", "api_version"]


def host_members(api):
    """MkwVkHost's function members in order, from vk_api.h's text"""
    host = api[api.index("typedef struct MkwVkHost {"):api.index("} MkwVkHost;")]
    return re.findall(r"\(\*(\w+)\)", host)


def host_table(backend):
    """The names host/rx_backend.c's vk_host is filled with in order, from its text (comments left out)"""
    start = backend.index("static const MkwVkHost vk_host = {")
    table = re.sub(r"/\*.*?\*/", "", backend[start:backend.index("};", start)], flags=re.S)
    return [v.strip() for v in table.split(",") if re.fullmatch(r"\w+", v.strip())]


def renderer_members(api):
    """MkwVkRenderer's function members in order, from vk_api.h's text"""
    table = api[api.index("typedef struct MkwVkRenderer {"):api.index("} MkwVkRenderer;")]
    return re.findall(r"\(\*(\w+)\)", table)


def renderer_table(replay):
    """The MkwVkRenderer members gpu/vk/vk_replay.cpp's mkwvk_init sets (t.member = ...), from its text"""
    return set(re.findall(r"^\s*t\.(\w+)\s*=", replay, flags=re.M))


def in_order(names, run):
    """Whether run is in names together, in its order (one place, nothing between)"""
    n = len(run)
    return any(names[i:i + n] == run for i in range(len(names) - n + 1))


def api_version(api):
    """MKWVK_API_VERSION"""
    return int(re.search(r"#define MKWVK_API_VERSION (\d+)", api).group(1))
