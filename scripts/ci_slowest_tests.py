"""The slowest tests in nextest's JUnit reports: `python3 -I scripts/ci_slowest_tests.py <junit.xml>...` prints the 25
slowest, then the total time by crate (CI's Rust job, to show where its time goes)"""
import collections
import sys
import xml.etree.ElementTree as ET


def main(paths):
    tests, crates, seen = [], collections.Counter(), set()
    for path in paths:
        try:
            root = ET.parse(path).getroot()
        except (OSError, ET.ParseError):
            continue
        for case in root.iter("testcase"):
            key = (case.get("classname"), case.get("name"))
            if key in seen:   # (the same report kept twice: once by name, once at the step's end)
                continue
            seen.add(key)
            secs = float(case.get("time") or 0)
            crate = (case.get("classname") or "?").split("::")[0]
            tests.append((secs, "%s %s" % (case.get("classname"), case.get("name"))))
            crates[crate] += secs
    for secs, name in sorted(tests, reverse=True)[:25]:
        print("%8.1f s  %s" % (secs, name))
    print("-- by crate (seconds of test time, not wall time) --")
    for crate, secs in crates.most_common(15):
        print("%8.1f s  %s" % (secs, crate))
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
