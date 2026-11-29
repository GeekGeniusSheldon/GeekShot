"""The vk_host table wires the keyboard policy after main's callbacks, and tolerates a later append.

Reads the real `static const MkwVkHost vk_host` initializer and `MkwVkHost` declaration. No compiler or game required.
    python -I -B tests/test_hos_ab_table.py
"""
import re
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]


def block(text, head):
    start = text.index(head)
    end = text.index('{', start) + 1
    depth = 1
    while depth:
        depth += (text[end] == '{') - (text[end] == '}')
        end += 1
    return text[start:end]


def table_names(backend):
    table = re.sub(r"/\*.*?\*/", "", block(backend, "static const MkwVkHost vk_host = {"), flags=re.S)
    table = re.sub(r"^\s*#.*$", "", table, flags=re.M)   # (#ifdef/#else/#endif lines share commas with entries)
    return [v.strip() for v in table.split(",") if re.fullmatch(r"\w+", v.strip()) and v.strip() != "NULL"]


def check(api, backend, when=""):
    names = table_names(backend)
    if names.count("hos_keyboard_counts") != 1:
        raise AssertionError("vk_host must wire hos_keyboard_counts exactly once" + when)
    if "int (*keyboard_counts)(int key);" not in api:
        raise AssertionError("MkwVkHost must declare keyboard_counts" + when)
    # Preserve the policy's slot when later versions append callbacks.
    i = names.index("hos_keyboard_counts")
    if i != names.index("game_menu_rows") + 1:
        raise AssertionError("hos_keyboard_counts must immediately follow game_menu_rows in vk_host" + when)
    version = int(re.search(r"#define MKWVK_API_VERSION (\d+)", api).group(1))
    if version < 49:
        raise AssertionError("keyboard_counts requires MKWVK_API_VERSION 49 or later" + when)
    host = re.sub(r"/\*.*?\*/", "", block(api, "typedef struct MkwVkHost {"), flags=re.S)
    if not re.search(r"\(\*game_menu_rows\)\(int \*count\);\s*int \(\*keyboard_counts\)\(int key\);", host):
        raise AssertionError("keyboard_counts must immediately follow game_menu_rows in MkwVkHost" + when)
    if version == 49 and (names[-1] != "hos_keyboard_counts" or
                          not host.rstrip("} \t\r\n").endswith("int (*keyboard_counts)(int key);")):
        raise AssertionError("keyboard_counts must be last in version 49" + when)
    return names


def main():
    api = (ROOT / "gpu/vk/vk_api.h").read_text()
    backend = (ROOT / "host/rx_backend.c").read_text()
    check(api, backend)

    # a callback appended after the row (a later version) is allowed: the row is not required to stay last in vk_host
    table = block(backend, "static const MkwVkHost vk_host = {")
    later = backend.replace(table, table[:-1] + "    host_later_callback,\n}")
    later_api = api.replace("} MkwVkHost;", "    void (*later_callback)(void);\n} MkwVkHost;")
    later_api = re.sub(r"(#define MKWVK_API_VERSION )(\d+)", lambda m: m[1] + str(int(m[2]) + 1), later_api)
    names = check(later_api, later, " (a later callback)")
    if names[-1] != "host_later_callback":
        raise AssertionError("the appended callback did not land after the row")

    # miswirings are refused: the row replaced, shifted onto another slot, or its declaration changed
    shifted = re.sub(r"    hos_keyboard_counts,.*\n", "", backend, count=1)
    shifted = shifted.replace("    game_menu_rows,", "    hos_keyboard_counts,\n    game_menu_rows,")
    for broken_api, broken_table, why in (
        (api, backend.replace("    hos_keyboard_counts,", "    wrong_callback,"), "a wrong callback"),
        (api.replace("int (*keyboard_counts)(int key);", "int (*keyboard_counts)(long key);"), backend,
         "a changed signature"),
        (api.replace("    int (*keyboard_counts)(int key);\n", ""), backend, "a row with no declaration"),
        (api, shifted, "a shifted callback"),
    ):
        try:
            check(broken_api, broken_table)
        except AssertionError:
            pass
        else:
            raise AssertionError("miswired table accepted: " + why)
    print("PASS: the keyboard callback keeps its slot and later interface versions may append fields")


if __name__ == "__main__":
    main()
