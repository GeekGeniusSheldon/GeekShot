"""Only the checks a change reaches, as one build job of the PC's queue: `dev.py test-changed` (also `mise run
test-changed`): tests/test.py --changed (tests/README.md) from where this checkout left main, or --base REV.
"""
import os
import sys

from . import common, jobqueue, vcs

ROOT = common.ROOT


def cmd_test_changed(a):
    from . import build
    base = vcs.resolve(ROOT, a.base) if a.base else build.fork_point()
    cmd = [sys.executable, "-I", "-B", os.path.join("tests", "test.py"), "--changed", "--base", base] + a.rest
    print("  " + " ".join(cmd))
    if a.dry_run:
        return 0
    return jobqueue.run("test-changed-" + os.path.basename(ROOT), "build", cmd, cwd=ROOT,
                        desc="the tests %s's change reaches" % os.path.basename(ROOT))


def add_commands(sub):
    p = sub.add_parser("test-changed", help="only the checks a change reaches (tests/test.py --changed), as one build job",
                       description=__doc__)
    p.add_argument("--base", help="the revision to compare with (default: where this checkout left main)")
    p.add_argument("--dry-run", action="store_true", help="say what it would run, and stop")
    # (any other argument, parts, -R ... included, goes to tests/test.py: dev.py's main hands them over as a.rest)
    p.set_defaults(func=cmd_test_changed, takes_rest=True)
