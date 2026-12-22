## Summary

<!-- In plain words a player could follow: what was wrong or missing, what this changes, and the result. For a fix,
     how to see the bug on main (where, the steps, what happens). Remove bullets below that do not apply (e.g. docs or
     internal cleanups). Then the files or functions a reviewer should read first. "Fixes #N" closes an issue on merge,
     "See #N" links one. -->

<what was wrong or missing, what this changes, the result>

- **What a player notices:** <visible change, or "nothing" for internal/dev-only changes>
- **Helps:** <which players, hardware, or setups benefit>
- **Unchanged:** <defaults or setups unaffected>

## Testing

<!-- Affects: where this can behave differently. "Nothing the game runs" for docs, tools and tests: test them as
     they are used. "Any platform" for a change the game runs the same everywhere (game logic, data, a mod): any Tier
     1 PC runs it. Otherwise name what differs: an OS (Windows, Linux, Steam Deck), a GPU vendor or driver, an
     upscaler, a build. The review bot reads this line and
     .forgejo/review-bot.toml's testing rules to decide what has to run before merge; it asks for nothing else.
     Tested: where you ran it (OS, GPU, driver), what you did and what you saw. A change the game runs ran in the
     game on your own PC; for a fix, the bug's steps no longer show it. Then the checks.
     Still to test: what hasn't run, one item each: a path or scenario Tested didn't reach (a rare one too), and each
     platform Affects names (for "any platform", any Tier 1 PC runs an item): where (OS, GPU, or a Test Farm tag), what
     to do, what to expect, and who runs it: the Test Farm ("@Beanstalk <what to test>" as a comment) or a person,
     "by hand". "None" when Tested covers it. -->

**Affects:** <nothing the game runs | any platform | which OS, GPU, driver, upscaler or build behaves differently>

**Tested:** <where, what you did, what you saw>

**Still to test:**
- <where>: <what to do>, expecting <the result> (<@Beanstalk ..., or by hand>)

## Measurements

<!-- main against this PR on the same PC, scene and settings, at least two interleaved runs each, the median
     (docs/dev/standards.md, "Measurements"). A perf change must show its gain. A switch this adds or changes: the
     default it ships at, and the numbers that chose it. Nothing to measure (docs, a test): replace the whole section
     with one line saying why. -->

**Verdict:** <did it help, by how much>

Setup: <OS, GPU, driver; the scene and settings; what was measured, how>

| | Before: main @ <commit> | After: this PR @ <commit> |
|---|---|---|
| <what was measured> | | |

## Risks

<!-- What could break, and where; how to turn it off (a switch) or that a revert is enough; what a player notices
     after updating (saves, settings.toml, the caches), or "nothing". Any cost (speed, memory, a setup that
     worked before) is measured above and named here. -->

<what could break, how to turn it off, what changes after updating>

## Checklist

<!-- Ready for review: every box ticked before it leaves WIP (forge.py pr ready checks them). When it applies: delete
     the boxes that don't, tick the rest. Ready to merge: ticked by you or the maintainer who merges. -->

### Ready for review

- [ ] One topic, on current `main`; the title is a Conventional Commit.
- [ ] Tested on my own PC, in the game for a change the game runs, as Testing says.
- [ ] `mise run test` passes (any failure that also fails on `main` is named).
- [ ] Measured against `main`, or Measurements says why there is nothing to measure.
- [ ] No game files, build output or hand-edited generated files; `third_party/` untouched; nothing GPL-incompatible.

### When it applies

- [ ] A fix: a game-free test that fails on `main` and passes here.
- [ ] A switch added or changed: it ships at the default the measurements chose, with its row in `gpu/vk/switches.def`.
- [ ] A check under `tests/` that reads changed source is updated, not weakened.
- [ ] The SPIR-V headers regenerated (a shader changed).
- [ ] Host code builds on Windows (llvm-mingw) and Linux, with UTF-8 paths.
- [ ] Screenshots of the same spot on `main` and here, for a change that shows on screen.
- [ ] Docs updated.
- [ ] AI assistance recorded with `Assisted-by:` / `Co-Authored-By:` trailers.

### Ready to merge

- [ ] Everything in Still to test has run, its results in Tested.
- [ ] Tier 1 hardware it can affect is tested (docs/dev/standards.md, "Hardware tiers"; "any platform": any Tier 1 PC).
- [ ] Approved in review, every comment answered.
- [ ] CI passes on the head; on current `main`, measured again or a comment says why the numbers still hold.
