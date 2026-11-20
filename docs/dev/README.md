# Developer docs

How to set up, build, test and ship a change to Longshot, the rules it meets, and how each part works. Player
documentation is in [../user](../user) and is published on the website. Start with [CONTRIBUTING.md](../../CONTRIBUTING.md);
agents also read [AGENTS.md](../../AGENTS.md).

| Page | Read it to |
|---|---|
| [Setup](setup.md) | take a PC from nothing to a built game: tools, the Tooling repository and plugin, the compiler, your dump |
| [Developing](developing.md) | build quickly, test against a base, use the job queue, run checks and the game, measure, profile, debug, and take a change from claim to merge |
| [Standards](standards.md) | know what a change must meet: switches, code rules, fixes and checks, measured gains, pull requests |

## Reference

How each part is implemented.

| Page | Covers |
|---|---|
| [Architecture](reference/architecture.md) | the lifter, host and renderer, the frame pipeline, memory, device policy, and the rules |
| [The build](reference/build.md) | the build's steps, compile levels, build switches, the compiler memory gate, build times |
| [Switches](reference/switches.md) | how the game reads switches, the options file, and the switches developers use |
| [Profiling](reference/profiling.md) | the profiling mode, frame trace, Tracy's zones, draw and performance statistics, the readers |
| [Control bridge](reference/control-bridge.md) | driving a running game from tools and tests: the protocol and `longshot_ctl.py` |
| [Pipeline state lists](reference/pipeline-states.md) | the shipped pipeline lists and the pipeline tour |
| [Releases](reference/releases.md) | versions, channels, the release workflow, making a release, signing, `tools.lock` |
| [CI](reference/ci.md) | what CircleCI and Forgejo Actions run, when, and on which runners |

Features: [crash window](reference/crash-window.md) · [fullscreen monitor](reference/fullscreen.md) ·
[input](reference/input.md) · [mods](reference/mods.md) · [NFC tags](reference/nfc.md) · [saves](reference/saves.md) ·
[upscalers and frame generation](reference/upscalers.md)

The Modding API's core, for people working on Longshot (mod authors read [docs/modding](../modding/README.md)):
[hook sites](reference/hooks.md) · [parity gates](reference/parity-gates.md) · [the controller's path and the mods'
input](reference/mods-input.md) · [the camera](reference/camera.md) · [items](reference/items.md) ·
[actors](reference/actors.md) · [the broker's network](reference/broker-net.md)
