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
    # the policy row follows main's last callback of that stretch: the table order is the struct's order
    i = names.index("hos_keyboard_counts")
    if names.index("hos_binding_is_default") > i:
        raise AssertionError("hos_keyboard_counts must follow hos_binding_is_default in vk_host" + when)
    # the version this field landed in, and that it is the struct's last field at this head
    version = int(re.search(r"#define MKWVK_API_VERSION (\d+)", api).group(1))
    if version != 49:
        raise AssertionError("MKWVK_API_VERSION moved: the row's ladder rung must be rechecked" + when)
    tail = api[api.index("int (*keyboard_counts)(int key);"):]
    if not re.match(r"int \(\*keyboard_counts\)\(int key\);\s*\} MkwVkHost;", tail):
        raise AssertionError("keyboard_counts is no longer the last MkwVkHost field" + when)
    if not when and names[-1] != "hos_keyboard_counts":
        raise AssertionError("hos_keyboard_counts must be the table's last entry at this head")
    return names


def main():
    api = (ROOT / "gpu/vk/vk_api.h").read_text()
    backend = (ROOT / "host/rx_backend.c").read_text()
    check(api, backend)

    # a callback appended after the row (a later version) is allowed: the row is not required to stay last in vk_host
    later = backend.replace("    hos_keyboard_counts,", "    hos_keyboard_counts,\n    host_later_callback,")
    names = check(api, later, " (a later callback)")
    if names[-1] != "host_later_callback":
        raise AssertionError("the appended callback did not land after the row")

    # miswirings are refused: the row replaced, shifted onto another slot, or its declaration changed
    for broken_api, broken_table, why in (
        (api, backend.replace("    hos_keyboard_counts,", "    wrong_callback,"), "a wrong callback"),
        (api.replace("int (*keyboard_counts)(int key);", "int (*keyboard_counts)(long key);"), backend,
         "a changed signature"),
        (api.replace("    int (*keyboard_counts)(int key);\n", ""), backend, "a row with no declaration"),
    ):
        try:
            check(broken_api, broken_table)
        except AssertionError:
            pass
        else:
            raise AssertionError("miswired table accepted: " + why)
    print("PASS: the row follows main's callbacks, is the struct's last field at 49, and a later append is tolerated")


if __name__ == "__main__":
    main()
