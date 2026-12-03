# Brief for the session that writes the object-space skinning kernel

This is the complete instruction the implementing session receives. It has access only to the files named here and to
the output of `check.py`.

---

Write `cloth_skin.cpp`, the host kernel for one part of the game's Havok cloth ("object-space skinning": a block of 16
vertices, each a 16-bit position blended by 1 to 4 bone matrices with 8-bit weights, in single precision), from the
specification in this folder. TIME BOX: 45 minutes; at 45 minutes stop and report where you are.

You may read ONLY these files in `C:\Repos\Longshot-work\longshot-dev\cloth-spec\skin\`: `SPEC.md`, `INTERFACE.md`,
`HARNESS.md`, `cloth_skin.h`, `cloth_wlane.hpp`, `cloth_common.hpp`. Do NOT open or search anything else: not
`check.py`'s source or the `harness` folder (run `check.py`, do not read it), not the folder
`longshot-dev\cloth-rewrite-tools`, not any Longshot repository or worktree (`C:\Repos\Longshot*`, `G:\Longshot*`) or its
git history, not the translated game code (`build-hookshot\...\gen`), not the game image, not other folders under
`longshot-dev`, `build-native` or `G:\agent-runs`, not notes. Your only feedback is `check.py`'s output (pass or fail, and
for a mismatch the case's inputs, the expected bytes and yours).

Write one file, `G:\agent-runs\cloth-spec\skin\cloth_skin.cpp`, in your own structure and names, implementing
`cloth_skin.h` exactly as `INTERFACE.md` describes. Follow `SPEC.md`'s formulas, operand order and evaluation order
exactly: the results must be bit-identical, float status flags included, and so must the values handed back for the
block's last vertex (`SPEC.md` 6: which ones depends on the influence count). You may include the kit's helpers
(`cloth_wlane.hpp`, `cloth_common.hpp`); `check.py` puts them beside your file when it builds.

Speed is a requirement, not a bonus: the kernel must be at least as fast as the numbers in `HARNESS.md` (section 3),
within measurement noise, for the game's float state and the clean one. Use SSE vectors for the common case (SPEC.md
5 says when host arithmetic gives the Arm's bits) and the lane-by-lane rules only where they are needed. If it stays
slower, report which part and why.

Check with (from `C:\Repos\Longshot-work`; `check.py` puts the compiler's folder on PATH itself):

```
venv\Scripts\python.exe -I longshot-dev\cloth-spec\skin\check.py G:\agent-runs\cloth-spec\skin\cloth_skin.cpp
```

then the same with `--bench --no-exact` for the speed (`--cases 2000 --seeds 11` is a quick exactness run while you
work; the default size takes about 5 minutes). Done means: `OVERALL: PASS` at the default size (seeds 11 and 12, 20,000
cases a seed, all three builds) and the bench at or under the numbers in HARNESS.md.

Report: done or not; the last check's summary lines (per build: blocks done by the kernel, MISMATCHES; OVERALL); the
bench numbers against HARNESS.md's; the file's line count; the elapsed time; anything in SPEC.md or INTERFACE.md that
was unclear or that you had to find out from a mismatch.
