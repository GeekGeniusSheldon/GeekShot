# Authoring textures, not shipped

These PNGs are the source material for the models in `../models/`. Every one of them is baked into the `.glb` that
uses it: the models carry their own textures (79 images embedded across the 24 files, none read by name at run time),
so the game never loads anything in this folder.

They sit in a dot-folder on purpose. A built-in (system) mod's shipped files are collected by the walker in
`game/crates/schema/src/system_mods.rs`, and that walker skips any name starting with `.` at every depth. Keeping them
here holds them in the repository for the next model rebuild without putting 12.1 MB the game never reads into every
install, and past `models/` where a future rebuild of a `.glb` will look for them.

The generator itself is not in this repository, and that is a gap worth naming. `make-props.py` in the authoring
workspace writes raw models from these scans; later passes, also outside the repository, bring each model under the
per-card triangle budget the props builder offers. The gap is large: a fresh run of that script writes 132,836 triangles
into `tree-decorated.glb`, where the shipped file carries 16,683. So `../models/` is the result of the whole chain, and
regenerating from `make-props.py` alone would not reproduce what ships. Carrying the generator and the budget passes
in-tree, with the steps in the order that produced these files, is recorded as a closeout item in #4368.
