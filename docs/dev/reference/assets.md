# Assets

How a content mod's skins, models and animations are made into the game's files on the player's PC, and what is known
of those formats. What a mod sees is [Assets](../../modding/assets.md) in the modding docs. Everything is
made from the mod's own files and the player's own game the first time the game starts with the mod, and kept in
`modcache/`: never a file of the game or one made from it in a mod or the repository.

| What | Where |
|---|---|
| Skins and the checks of a mod's model and animations | `game/crates/content/src/assets/mod.rs` |
| Models (BFRES): read, checked, renamed | `game/crates/content/src/assets/bfres.rs` |
| Textures (BNTX), BC7 blocks, a mod's PNG or KTX2 images | `game/crates/content/src/assets/{bntx,bc7,png,ktx2}.rs` |
| A mod's sound made one of the game's streams (BWAV) | `game/crates/content/src/assets/bwav.rs` |
| The output recipes (`bntx:`, `bwav:`, `zs:`; an alias's `game:` is the stage's, `make_copy`) | `game/crates/content/src/assets/recipe.rs`, `game/crates/api/src/loader/stage.rs` |
| A mod's glTF model, drawn by the world layer (not a game file) | `game/crates/content/src/assets/gltf.rs`; [World](world.md#shapes-and-models-in-the-scene) |
| The checks | `cargo test -p content` |

## Skins

The copied actor's model is `Model/<ModelProjectName>.<FmdbName>.bfres.zs` (its ModelInfo component's names). A skinned
actor's model is a copy of it, `Model/<project>.<FmdbName>.bfres`, `project` being its own `<word>_<id>` (its
ModelInfo's ModelProjectName and its ActorInfo row set to it by the content stage), whose materials name `<project>_<n>`
for each texture the skin gives, in place of the game's. `Tex/<project>_<n>.bntx` is the mod's PNG made a BNTX in the
game texture's own colour space and channels, encoded BC7 or left RGBA8; a texture the game has no file of is taken as
sRGB colour. Every other texture and byte of the model is the game's.

## The formats

- **BFRES** (`bfres.rs`): the header `"FRES    "`, version 10.x (the game's are 10.4.0); a string pool (`_STR`) and a
  relocation table (`_RLT`); one model (FMDL) with its skeleton and materials; a material (FMAT, 0xB0 bytes) names its
  textures by an array of string pointers at +0x20, the count at +0xA2; a skeleton (FSKL) its bones (0x58 bytes each,
  the count at +0x38). A rename changes no structure: the new names are strings added to the pool (in the room between
  the pool and the GPU buffers, or before the relocation table, which moves), and the pointers are set to them. Every
  offset is checked before it is read.
- **BNTX** (`bntx.rs`): header version 4.1.1, platform `"Ounc"`, one BRTI, its data in a BRTD at 0x1000, the
  relocation table after it; the texture block-linear in the Switch 2's GOB (the Tegra X1's with the offset bits 5 and 6
  swapped), the block height of a level the first's lowered to its rows. R8G8B8A8 and BC7, unorm or sRGB, are written;
  BC7 by the port of bc7enc (`bc7`).
- **BWAV** (`bwav.rs`): DSP-ADPCM, one or two channels, with a loop; the layout is the one `host/audio_source.h` reads.

These were read from the game's own files on a PC with the game; each writer remakes the game's files byte for byte, or
renames them leaving every other byte as it was, as the game-free tests check against vectors with no game data.

## Models and animations of a mod

`content.model` serves a model file the mod brings; the start checks it against the copied actor's model and says in the
log which bones the actor's components name that it lacks. An actor's `animations` puts `.anim.bfres` files of the mod in
its Animation component's `AnimationResources`, before or after the game's; each is checked against the actor's model,
and the log names its clips and the bones it moves that the model lacks.

**The row too.** The actor's `ActorInfo` row has an `AnimationResources` of its own: the same files in the same order as
the component's in each of the 148 actors compared, people, animals and objects. A run in which only the row of a copied
character was changed showed the clips of the added file, so the row is read; whether the component is read too is not
known, and both are written (`plan/outputs.rs`, `animation_rows`: rows ops that add inside the row, so two mods'
changes of one game actor's are both there). The game's rows have no empty list: a row with no files has no
`AnimationResources`, so a row add at a list's start or end makes the list (`patch/apply.rs`, `apply_row`), as the pack's
component patch does for a list neither the file nor its parents have (`pack.rs`, `patch_doc`). A retargeted file's entry
has `IsRetarget` in both and `RetargetModel` in the component only, as the game's do; `{ from }` copies them. **The game's own files** (`{ game }`, `{ from }`) are read from the player's game
as the outputs are made: `GameFiles::animations_of` is an actor's list. They are named in the lists and checked as a mod's
are; nothing of them is copied.

**What is said of a character.** `Content::notes`, as the outputs are made, kept in their folder (`notes.txt`) and said at
each start: no clip of a walk (`WALK_CLIPS`) for a walker of a routine, none of standing (`WAIT_CLIPS`) for a walker or a
new actor with a schedule. Of the game's 342 people and animals with a schedule, 18 have no clip of standing and are given
one by their schedules and talks wherever they are; of the 75 whose schedules walk a rail or go home, one has no walk, a
poe that floats along (its `MovingAS` is another). So both are said and neither is refused.

**Seen in a run** (Windows, RTX 3080, Kokiri Forest as a child, 2026-11-29, hidden): of two copies of one body with no clip
of standing, the one given another actor's files (`{ from }`) stands, the other holds its arms out; of two copies of one
with no walk, each with a patrol of its own, the one given a file of the game's (`{ game }`) walks its path round and round,
the other stays where it is placed (in two places).

`longshot-mod skeleton` writes a model's bones
as glTF from the player's game, and `longshot-mod anim` writes a glTF's animations as an `.anim.bfres` of the mod's own
curves.

## glTF to BFRES: design

There is no converter from glTF to the game's models. The game's models are BFRES 10.4 with data the community's tools
do not write (the mesh programs' per-shape data is one of the open questions). What exists today:

- a mod's glTF model is read by `content::assets::gltf` and drawn by the [world layer](world.md#shapes-and-models-in-the-scene)
  as a static mesh, not as a game actor's model;
- `content.model` takes a BFRES file the author made, checked as above;
- skins rename a copied game model and give it new textures, which needs no new mesh;
- a [static mesh](../../modding/assets.md#static-meshes) (`mesh`, and props) is the one mesh built into a game model:
  `content::assets::bfres::mesh` swaps a `.lsmesh` (which `mod mesh` makes of a glTF, with no game file) into one
  named shape of the copied actor's model on the player's PC. That shape keeps its material, shader binding and
  vertex layout, and the mesh is bound to the root bone. A mod ships only its own geometry and image, never the
  game's model.

A converter for whole models (several materials, skinned to the copied actor's skeleton) is not yet built.

## What a game run has to confirm

No game run has shown a skin, a model or a clip of a mod yet. A first run should confirm:

- A skinned actor ([red-cucco](../../modding/examples/red-cucco)) draws with the mod's images, the right way
  up and in the right colour space, with BC7 and RGBA8 both.
- A model given with `content.model` draws, and the bones the log names as missing are the ones that do not move.
- A clip of the mod's ([puffed-cucco](../../modding/examples/puffed-cucco)) plays in place of the game's of the
  same name, with `order: "first"` or `"last"` (which of two clips of one name the game plays).
- A replaced music stream plays and loops (also in [Content](content.md#what-a-game-run-has-to-confirm)).
