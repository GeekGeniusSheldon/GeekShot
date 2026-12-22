# Ray tracing

Longshot can ray trace five effects over the game's own frame: ambient occlusion, sun shadows, shadows of the lamps nearby,
global illumination (one diffuse bounce) and reflections. The game's renderer is left as it is. The scene's geometry is kept as Vulkan
acceleration structures, and each effect enters the frame where the game computes the same thing: AO and sun shadows in
the game's screen-space light mask, the bounce light and the reflections inside the game's own lighting programs.
Everything is off by default.

The code is in `gpu/vk`: `vk_rt.h` (the interface), `vk_rt_scene.cpp` (the acceleration structures), `vk_rt_mask.cpp`
(AO and sun shadows), `vk_rt_gi.cpp` with `rt_gi_spirv.h`, `vk_rt_refl.cpp` with `rt_refl_spirv.h`, `vk_rt_lamps.cpp` (lamp
shadows), and the shaders
`gpu/vk/shaders/rt_*`. The head of each `.cpp` file describes its pass and its switches.

## Turning it on

The Graphics tab's Detail section has an experimental **Ray tracing** row, shown only where the device traces (below) and, from
NVIDIA, is an RTX card: NVIDIA's driver runs ray queries in software on its cards without ray tracing cores (GTX 10 and 16,
TITAN Xp and V, Quadro P and T), and every card with the cores has RTX in its name (`gpu/vk/rt_offered.h`, the capability `rayTracing`). It
is a preset, Off, Low, Medium or High (`ray_tracing_preset`; Custom when the rows were set by hand), and its
link opens the **Ray tracing settings** page with the seven rows it sets (`game/mods/graphics/mod.toml`; the levels,
`game/crates/api/src/settings/ray_tracing.rs`):

| Row | Setting | Off | Low | Medium | High |
|---|---|---|---|---|---|
| Ray-traced ambient occlusion | `rt_ambient_occlusion` (Off, Low, Medium, High, Ultra) | Off | Low | Medium | High |
| Ray-traced sun shadows | `rt_sun_shadows` | Off | On | On | On |
| Ray-traced lamp shadows | `rt_lamp_shadows` ([its part](#lamp-shadows)) | Off | Off | Off | On |
| Ray-traced global illumination | `rt_global_illumination` | Off | Off | On | On |
| Ray-traced lantern lights | `rt_lantern_lights` (needs global illumination; [Lantern lights](#lantern-lights)) | Off | Off | Off | On |
| Ray-traced reflections | `rt_reflections` | Off | Off | On | On |
| Reflections: max roughness | `rt_reflections_roughness` (Low, Medium, High, Max; [Reflections](#reflections)) | kept | kept | Low | Medium |

The levels go from the cheapest to the most GPU time; they are provisional until each is measured. The AO's Ultra and the
roughness's High and Max are the rows' own, past High. Every row is read every frame, so each applies at once
([The AO in the game's SSAO image](#the-ao-in-the-games-ssao-image) for the AO's steps).

`RX_VK_RT=<bits>` sets the parts for one run and replaces the rows: 1 AO, 2 sun shadows, 4 GI, 8 reflections, 16 lamp shadows, 32 lantern lights (31: the first
five; `0`: all off, whatever the rows say; 32 without 4 is dropped).

The game draws its plants with mesh shaders, whose output can only be read back through the compute fallback: the
plants are put in the structure by running that fallback for capture alone, in both mesh modes (see
[Mesh-shader foliage](#mesh-shader-foliage)). Their sun shadows are traced in both modes. Setting `mesh_program_path` to compute (`RX_VK_MESH_SHADERS=compute`) draws them through the
fallback too; it costs about 1.3 ms of GPU a frame at 4K on its own, and changes the program cache's stamp, so its first
run translates the programs again.

Global illumination and reflections change the game's lit programs: a draw of one takes a patched copy of it, its lit
variant (`vk_rt_lit.cpp`), made on a worker the first time the draw wants it, with its pipelines (the graphics pipeline
and, on the mesh fallback, its compute pipelines) built behind every build of the game's own (`jobs_push_late`). Until all
of them are made the draw keeps the plain program, so a row switched on shows the game's own lighting for a moment, never a
missing object, and no draw waits for a variant. A variant's pipelines are not in the pipeline state lists, so each start
makes them again as they are drawn (from the driver's pipeline cache once it has them). A mod's
[coat](architecture.md#the-coat) is a lit variant too, with either row, both or none.

## Requirements

| Needed | What for |
|---|---|
| `VK_KHR_acceleration_structure`, `VK_KHR_ray_query`, `VK_KHR_deferred_host_operations`, buffer device addresses | every ray-traced part |
| a driver that takes acceleration structure build inputs in imported host memory | the bottom levels are built from the game's vertex and index buffers where they are |
| push descriptors | AO and sun shadows, GI, reflections |
| null descriptors | reflections |
| `VK_EXT_opacity_micromap` (optional; `RX_VK_RT_OMM=0` turns it off) | alpha-tested models, foliage cards and the ground's holes cut by their alpha in the structure; without it they are whole triangles |
| `VK_KHR_ray_tracing_position_fetch` (optional; `RX_VK_RT_FETCH=0`; off by default on AMD's Windows driver with the proprietary shader compiler, `=1` forces it) | the geometric normal of a hit, for GI's and the reflections' off-screen hits |

The extensions are asked for whenever the device has them (`RX_VK_RT=0` asks for none): the rows change while the game
runs, and a device's extensions are chosen once. The log says what was found: `vk: rt: this device has no <extension>:
no ray tracing`, or `vk: rt: RX_VK_RT=<n> ...: the scene is kept as acceleration structures` (or `no ray tracing on this
device`), then whether opacity micromaps are on. `RX_VK_RT=<n>` in that line is the mode in use, also when it came from
the menu.

Without ray tracing on the device the rows are not shown and `RX_VK_RT` does nothing. Nor is there a fallback without a
top level: a frame that has none yet (a new place's first frames) runs no pass, and the game's own picture shows.

## How it fits into the frame

The game is a forward renderer with no G-buffer. A frame (Kokiri Forest) is a depth pre-pass into the scene's D32F target,
the game's SSAO as compute dispatches at half size, the sun's three cascades (D16, 1600 x 1600), an RGBA8 light mask at
the scene's size that the characters' shadow maps and then a full-screen combine write, and the forward lighting draws,
which sample that mask. The translucents (the water too) come after the fog's composite (`1a7482c0ec9991ea`, the world's lighting composite: the
renderer is told it by the game side, [program hooks](architecture.md#program-hooks)).

Every draw is shown to the parts before it is recorded (`scene_note_draw`, `mask_note_draw`, `gi_note_draw`), and
after (`*_after_draw`). `rt::view()` is the frame's camera (view, projection, jitter, the frame before's
view-projection), depth target and sun, taken from the first draw into the scene's colour and depth targets, the
pre-pass; a larger target drawn later in the frame takes it over. No target under 320 x 180 (`rt::kSceneMinArea`, the
scene part's floor too) is the scene: in Market_Child the game draws a 128 x 128 environment probe at the player before
the scene on most frames, and its camera, 3.8 m from the scene's, was the view until the scene's draw. The cut is judged
again by each camera a frame takes, and logged (`vk: rt: a cut (frame N): ...`, the first 40) when the next frame starts,
by the camera the frame ended with. The sun is minus the depth row of cascade 0's matrix in the scene block, turned to the world.
`rt::scene_tlas(cmd)` builds the frame's top level on its first call and returns the same one after; AO and sun shadows
call it at the light mask's combine, GI and reflections before the first lit draw into the scene's colour.

With every row off (and `RX_VK_RT` unset) the hooks are not called and no module is changed, but the device is still made with the ray tracing extensions and features where it has them (acceleration structures, ray queries, deferred host operations, and opacity micromaps, position fetch and transform feedback where listed), and the game's memory pools and their mirrors are made with the acceleration structure build-input usage: a row then turns on without a restart. Each kind of pool buffer the device makes (a device buffer, imported host memory, a sparse buffer, a dma-buf import and a sparse buffer of them on Linux) is probed with that usage once, as the device is made; one the driver refuses means no ray tracing on that device, and the pools keep their usage without it. `RX_VK_RT=0` asks for none of it.

The parts depend on the order of the command stream: mesh draws are captured right after the pre-pass draw that made them, the top level is built at one point of the frame and read by later draws' descriptor sets, and the lit colour is kept at the fog's composite for the next frame's rays. The renderer replays on one thread, in the stream's order.

## The scene

`vk_rt_scene.cpp` keeps what the other parts trace against.

- **Static models**: indexed triangle draws of the depth pre-pass (draws that write depth into the frame's largest
  B10G11R11 (or, with Native HDR, RGBA16F: [HDR](#hdr)) + D32F target whose vertex uniform buffer 3 is a camera of that size). A bottom level a geometry, built once
  from the game's buffers in place and again only when the game wrote those pages. Its instance carries the draw's
  object-to-world matrix (the first 48 bytes of vertex uniform buffer 4, plus an origin at 0x40).
- **Skinned characters**: skinned into a buffer of ours each frame by `rt_scene_skin.comp` from the game's vertex stream
  and a copy of the bone palette, over the number of influences the draw's block says. Its bottom level is built in
  full once every 16 frames and refitted in place on the frames between (`VK_BUILD_ACCELERATION_STRUCTURE_MODE_UPDATE_KHR`,
  `rt_refit.h`): the triangles are the same, only the pose moves them, so the rays hit what a full build would, the tree's
  boxes only looser where the pose stretched them. A full build again whenever its index stream was written or its counts
  changed; `RX_VK_RT_REFIT=0` builds it in full every frame. An object is
  known by the mean of its bones' positions (within 4 m), not by the order of the draws, and one drawn again by another
  pass within 25 cm is placed once. An object drawn on 8 frames or more stays in the top level in its last pose while
  the camera does not draw it (the lanterns, signs and people behind the camera stay in the reflections); it is let go
  when its place is in view within 40 m and the game has not drawn it for 3 frames, when another object of its geometry
  drawn this frame stands within 0.5 m, on a loading gap or a 30 m camera jump.
- **The height-field ground**: evaluated by `rt_scene_terrain.comp` (grid, height texture, level-of-detail morph) and
  cut by the game's hole map, so a cave's mouth or the floor over an interior is open.
- **The sun's cascades** (depth-only D16): what casts into the picture from outside the camera's view is only drawn
  there. The same geometry at the same place is in the top level once, also within 2 cm (the rotation rounded to
  1/256, 2 cm cells and their neighbours), so a cascade's copy and the camera's do not both stand when their rounding
  falls apart. An instance not drawn this frame (the static shadow map's, a remembered model) is also left out where
  the frame has placed its geometry within 2 cm and a rotation within 0.05, so a card the wind turns is not in twice, as
  captured while the area loaded and as drawn now.
- **Late draws**: what writes the scene's depth after the top level was built and was not in the pre-pass, carried into
  the next frame's.
- **Remembered models**: a static model the pre-pass has drawn at one place for eight frames stays in the top level as a
  caster (`0x80`; a cutout stays a cutout) on the frames it is not drawn. Indoors no cascade draws the walls and roof, so
  the Temple of Time's vault left the structure whenever the camera looked level and the sun's rays reached the floor
  (40 % of the picture open to the sun; 0.2 % with this). It is let go when its memory is rewritten, its bottom level is
  freed, a frame passes with no scene (a loading screen) or the camera jumps 30 m, so the last area's models (which stand
  at the same coordinates) are not kept. A roof the camera has not drawn since arriving is still missing. A model is
  remembered also when a cascade placed it at that place first (the cascades draw before the camera's pass).
  `RX_VK_RT_REMEMBER=0` turns it off.
- **The static shadow map's casters**: the game draws its 12288 x 12288 static shadow map (D16) once, while an area
  loads (some 2000 to 3600 depth-only draws in a frame or two, with no scene yet). Its draws are noted as the cascades'
  are and kept in a set of the area's own, placed every frame as `0x40` / `0x80` like a cascade's draw, a caster once by
  its geometry and place, so what the camera never shows and no cascade reaches still shades (the mound by Link's house,
  the cliff across Kakariko's terraces). Its mesh-shader draws (trunks, rocks; 24 to 56 a batch) run through the
  fallback's stages once, and `rt_scene_mesh.comp` writes their triangles into a pool that lasts the area (192 MB;
  `rt_scene_omm.comp` a card's opacity states); their bottom levels are built once the counts
  are read back (`0x80`, cards `0x88`). The set is let go when the map is drawn again after a loading screen (another area); a map drawn again
in part without one (the Market, Kakariko redraw a few to a few dozen draws now and then) adds its casters to the set,
the same caster once, and its mesh draws are not taken again (the Market kept 37 casters of 1572 before, now 1572 to 1600).
Past 25000 casters the set starts again. A scene that draws no static map of its own (the drawbridge) keeps none: 30 frames
after a loading screen that let casters go with no new batch, the area before's last ones are let go too.
  A caster (or a carried draw) whose vertex or index stream the game wrote since it was noted is never built from it
  unchecked: noted before the last loading screen it is let go; otherwise its indices are read first and it is let go when
  one reaches past its vertices (another area's data there made a GPU fault after a teleport).
  Kakariko: 1966 draws, 1830 kept; Kokiri: 3629, 3560,
  56 mesh draws with 231665 triangles.

Not taken: blended draws (the water's surface), the camera's instanced quads (sprites), terrain patches with another
placement rule, characters in the cascades (they would be in twice). A small environment probe the game renders some frames with
cameras of its own is not a scene: nothing under 320 x 180 (`rt::kSceneMinArea`) is, and mesh draws must have the scene's camera block.

Builds are limited a frame (400000 triangles), so a new area fills over a few frames. Bottom
levels unused for 900 frames (the terrain's strips, the leaves' cuts and the
materials by geometry follow it, the capture's vertex modules twice it), or past a budget, are let go: an eighth of the card's video memory, 768 MB for a card of 8 GB or
less, at most 4096 MB (`RX_VK_RT_BLAS_MB` sets it; 2048 MB on 16 GB, where the market of Castle Town wants about 1200). Every 600 presents the log has a status line
(`vk: rt scene: ... bottom levels ...`); the static shadow map's batch has one of its own. A logged frame
(the 200th frame with a scene, with `RX_VK_RT_LOG=1`) lists every placed instance, the remembered models and the
skinned objects.

### Instance masks

An instance's mask says what it is (`vk_rt.h`), so each ray takes what it should:

| Mask | What |
|---|---|
| `0x01` kOpaque | the solid world in view: static models, the ground, and in compute mode the solid mesh draws (trunks, a rock arch, vines) |
| `0x02` kCutout | drawn with an alpha test (the fragment stage discards and samples a 2D texture, or alpha to coverage): fences, plant cards, mushroom rims. Cut by their alpha |
| `0x04` kSkinned | skinned characters |
| `0x10` kFoliage | compute mode: the scene's mesh-shader cards (grass, flowers, ferns, leaves) the camera's culling left. Cut, two-sided |
| `0x88` kCascade + kCaster | compute mode: the cascades' foliage cards, leaves as the sun sees them whatever the camera shows. Another level of detail than `0x10`'s |
| `0x80` kCaster | the world out of the camera's view: a model only a cascade drew this frame that the pre-pass has drawn before, the cascades' solid mesh draws, the static shadow map's casters, and draws captured by transform feedback (falling leaves) |
| `0x40` kBlocker | a model only the cascades ever drew: the game's shadow-only blockers (a sheet over Hyrule Field's forest tunnel), and a caster not yet seen by the camera. For the sun alone |
| `0x20` kLate | static draws carried from the frame before (flat sheets over Kokiri's paths). No part's rays take it |

The masks in use: AO `0x17`, sun `0xdf`, GI `0x97` (its hit's own sun ray `0xdf`; `0x05` on a device without
micromaps or position fetch), reflections `0x97` (`0x85` without micromaps; their hit's sun ray `0x9f`). Keep `0x40` out of everything but the
sun: a shadow blocker is an invisible wall.

Nothing is culled, and `rayQueryGetIntersectionFrontFaceEXT` is the rasterizer's front face (draws whose NVN front face is
clockwise are flagged counter-clockwise, since the game's clip space is OpenGL's).

### Opacity micromaps

Alpha-tested models (`rt_scene_cut.comp`, 256 micro-triangles a triangle), mesh-shader
cards (`rt_scene_omm.comp`, 64) and the ground's holes are cut by two-state opacity micromaps made
from the game's own alpha textures, so a ray passes where the game discards with no texture lookup. Everything is
`FORCE_OPAQUE`: a ray query is one `rayQueryProceedEXT` with nothing to confirm. **A shader only gets the cuts when it
declares them**: `#extension GL_EXT_opacity_micromap : require` and `gl_RayFlagsForceOpacityMicromap2StateEXT` among the
ray's flags. Without that the driver took every cut triangle whole (measured). A module declaring that extension, or
`GL_EXT_ray_tracing_position_fetch`, must not be made on a device where `rt::scene_cuts()` or
`rt::scene_position_fetch()` is false: GI and the reflections build their shaders both ways.

### Mesh-shader foliage

A native task/mesh draw has no vertex buffer, and Vulkan cannot capture a mesh stage's output, so with native mesh
shaders the grass, flowers, ferns, the trees' leaves and some trunks and rocks are not in the structure (a third of
Kokiri Forest's pixels). With `RX_VK_MESH_SHADERS=compute` the renderer's fallback writes each primitive corner to a
records buffer; right after the fallback's stages have written the records of such a pre-pass draw, still outside the
draw's pass (`scene_fallback_recorded`, called from `fallback_record`), `rt_scene_mesh.comp` turns them into world-space
triangles and a bottom level is built from them. The capture comes before the draw rather than after it, so no pass of
the game's is ended for it, and it records no barrier of its own: the barrier after the fallback's stages already orders
the records, the game's draw after it only reads them, and what the capture writes (its range of the mesh arena, its count
slot, a card's micromap states) is read only by the frame's builds, behind their barriers. The records are the thread's
one buffer, reset by its next fallback draw, so the captures cannot wait to run together at the end of the frame without
a copy of each draw's records. Each mesh draw is captured every 4th frame, in turn, so a blade
of grass in the structure is up to 3 frames behind the wind. The cascades' own mesh draws are captured the same way.

A mesh draw is known from frame to frame by its program and its place among that program's draws in the frame; a cascade's
also by the cascade, its place among the frame's cascade blocks (`cascade_pk`). Each cascade culls the same programs apart, so
keyed by program alone the nth draw was another cascade's triangles as soon as one cascade drew more or fewer of them, and a
bottom level kept from a frame before held another cascade's draw: after a save's reload in Hyrule Field the sim turf's sun
shadows flickered (an RX 7900 XT, no opacity micromaps). A kept bottom level is also used only for the same program, cascade
and winding (`mesh_same`), compared before the entry is written. A draw captured in a frame is not kept on a later one until
its build is recorded: its cut-outs' bits are baked in place for the new triangles, and a build left out by the budget is
captured again next frame. A refused bake (no room for the bits) takes the draw's bottom level away until a bake is had,
rather than placing it whole and solid. The bits are baked again when the cards' texture is another (by its creation
number) or a texture pack replaced its pixels.

A corner the game parks off the view (a faded foliage instance, a particle out of its life) comes back from the clip-space
unprojection at a finite but far place, and its triangle would span the area: every ray traverses it and the sun draws a
huge flickering shadow (Kokiri Forest at Foliage distance 125%: the rays' pass 0.45 to 7.8 ms). So `rt_scene_mesh.comp`
unprojects a triangle's three corners together and leaves it out when an edge is longer than 30 m (2 m for a falling
leaf's draw; 30 m for the others). The static shadow map's pool, the world's own geometry, is not checked. With the
check off and down to 0.05 m, the sun and AO views of five areas at Foliage 100% differ no more than two shots of the same
camera do.

With native mesh shaders (the default) the same capture runs for the ray tracing alone: after a native task/mesh draw of
the pre-pass or of a sun cascade whose bottom level is due, `draw()` runs once more with the program's compute fallback
variant (`mesh_fallback_forced`), its task and mesh stages writing the records and nothing drawn, and the cards are cut by
micromaps as in compute mode. In Kokiri Forest that is 23 mesh draws a frame, about a quarter of them run through the
fallback each frame. `RX_VK_RT_NATIVE_MESH=0` turns it off. The first native run in an area translates and compiles the
fallback variants (a slow first minute).

### Draws placed by their own vertex stage

Some cascade draws place their triangles by a rule the scene cannot read: the Lost Woods' falling leaves take each
particle's place, spin and age from storage buffers. Such a draw (its vertex stage has the particles' camera block,
uniform buffer 13) is recorded once more right after itself with its own vertex stage, the rasterizer off, and its clip
positions captured by `VK_EXT_transform_feedback` (`rt_xfb_capture` in `vk_draw.cpp`; the vertex module is a patched
copy made on a thread). `rt_scene_mesh.comp` turns the positions into world triangles, one bottom level a draw, rebuilt
every 4th frame like the mesh draws. Its instances are `0x80`: the sun and the reflections take them,
AO does not. On by default (`RX_VK_RT_XFB=0` turns it off): it was off for a day after the device was lost in the Market on a run's
first capture of two particle draws. Found since: with threaded rendering the capture's three calls reached the command
buffer at once from the replay thread, ahead of the queued pass and pipeline they belong to. They were first made to wait
for the recorder thread (`boundary(B_DIRECT)`, as the structure builds do) and now go through the recorder themselves, in
their place among the pass's commands (`xfb_capture_begin`, `xfb_capture_end`); a capture asked for belongs to the thread
that asked. With the waits, a core-validation run with it on (Kokiri -> Market) showed none of the lost run's messages
and lost nothing, as did a stress run Kokiri -> Market -> drawbridge -> Hyrule Field with the falling leaves' capture. The extension is asked for whenever the device lists it and `RX_VK_RT` is not 0, as the others are (the rows change
while the game runs); `RX_VK_RT_XFB=0` turns the capture off, not the extension. In the
Lost Woods the status line's count of cascade draws left out went from 5.5 a frame to none. The same leaf seen by two
cascades is in twice, at the same place. The capturing vertex stage is made from the program's SPIR-V: a program translated in this run
hands it over at `program_cache_save` (the vertex stages of the programs that would be captured, at most 512 kept), and a
program loaded from the cache file is read by a background scan, so the particles are in on an area's first visit too. A
capture that does not run is counted among the left-out draws as "not captured", with the reason logged, and retried
every 180 frames.

Kokiri's falling leaves (program `5bea5f63bbd3d665`, an instanced quad the vertex stage places from the game's particle buffers) are drawn over the lit scene, depth tested and not written, and in none of the cascades, so the game gives them no shadow at all. Their scene draws are captured the same way every frame (`leaf_note`), on by default and apart from `RX_VK_RT_XFB` (`kLeafProgram` names the program). They are drawn after the frame's top level is built, so their triangles go into an arena of their own (32 MB) and are placed in the next frame's. Their instances are `0x40` (kBlocker): only the sun's rays take them (the mask pass, and GI's own ray toward the sun), not reflections, AO or GI's bounces. Each leaf quad gets one opacity micromap, cut by its texture's alpha (`rt_scene_cut.comp`, level 5, `RX_VK_RT_LEAF_CUT_LEVEL`; `RX_VK_RT_LEAF_CUT=0` takes whole quads), and every captured triangle points at its leaf's own through a 16-bit index stream (t % the leaf's triangles, up to 64). The sun's rays take them with the cards, every hit a hit (a leaf near the ground showed the ray from under it its back, inside the back-face rule's 0.25 m). The leaves lying on Kokiri's paths (program `4a91d92f1b5a8d3e`, 24 a draw) are flat on the ground and are left out: a leaf there casts nothing a ray can see. Measured at the Kokiri spawn: about one leaf draw a frame, about +0.2 ms GPU (9.6-9.8 ms before, 9.8-10.0 after), the top level's CPU time unchanged (4.7-4.8 ms); nothing at the Market.

Over 17 areas in the native mode (Kokiri Forest, the Lost Woods, Hyrule Field, Lake Hylia, inside the Deku Tree,
Kakariko, the Graveyard, the Market, Hyrule Castle, the Sacred Forest Meadow, Death Mountain Trail and Crater, Goron City,
Zora's River, Domain and Fountain, Gerudo Valley) no sun cascade draw is left out, and the structure
agrees with the game's depth on 88 % (the Graveyard's foliage edges) to 99.9 % of the screen.

Measured against the game's depth (share of the pixels the game drew where a camera ray stops on the same surface,
`RX_VK_RT_DEBUG=tlas`): Kokiri Forest 65 % with native mesh shaders, 90 % in compute mode; in compute mode 87 % (the
Graveyard, foliage) to 99.7 % (Goron City, Dodongo's Cavern) over 15 areas. What is left is leaf edges and wind.

### Materials and hit normals

`rt::scene_materials()` is 4096 `vec4` records, an instance's custom index its record: the mean of its albedo texture
(the first 2D texture a lit draw of the geometry samples through an sRGB view, linear; 0.5 grey until known) and its mean
alpha. The ground's colour is read from the ground's own lit shader rule, one colour a patch. A second block of 4096
records follows (`scene_materials` is 131072 bytes): record 4096 + the slot is the material's emission, rgb linear in
the albedo's scale, its alpha 1 when the material is known to glow, zero until written (see `vk_rt.h`). The game has no
emissive texture: the glow of the lanterns' program family (constant buffer 5 indexed at run time) is a light inside the
object added last to the output, `E = c5[106] * M * G * C`, the colour `C` from a table in constant buffer 5, `G` the
light's power over its radius squared times a falloff (the mean over the geometry's vertices of
`min(1, (radius / d)^2)`, N.L a half), `M` the red channel of a material texture the program names (none where that is
a screen buffer). `rt_scene_emission.comp` writes the mask's mean times the colour, again when it changes by a tenth (the
lanterns flicker), every 8 frames at most; a glowing geometry has its own slot. At the door lanterns of Link's house
both glow in `RX_VK_RT_DEBUG=tlase`.
A program whose glow words are all the defaults (intensity, power, radius and colour exactly 1: Link's tunic) writes none;
the lanterns' radius is 0.09 to 0.12.
A few programs colour a pale texture by a tint: the rupees' (`a5ab9e9efb5f0553`) take their albedo as the texture times
`c5[32..34]` (green 0 0.29 0, blue 0.014 0.05 1), so their record, the texture's mean alone, was grey-white in reflections
and GI. For the rupees' program the record is the mean
times that tint, one record a geometry and object block, so a green and a blue rupee of the same geometry keep their own.
Their program also adds `c5[106]` x 30 x a sphere map's colour (looked up by the view-space normal) to its lit sum, so a
rupee is drawn far brighter than its albedo lit flat. Its emission record is `c5[106]` x 30 x that texture's mean (the
program's second sRGB material texture), so a reflection
finds an off-screen rupee about as bright as an on-screen one.
The same words mean other things in other programs (integers, or 0 0 0), so the tint is not read for every program. With position fetch a hit's
triangle normal is `normalize(cross(...))` of its fetched corners (see the comment on `scene_position_fetch` in
`vk_rt.h`): flat, no vertex normals.

Open: textured hits (a UV a hit and an array of the albedo textures; only the cutout family's UV stream is known),
alpha-tested parts of skinned characters (whole triangles) and the wind's sway.

## AO and sun shadows

`vk_rt_mask.cpp` rewrites the game's light mask right after the draw that completes it.

### The light mask

Read from the lighting programs and then measured by forcing each channel. Blend MIN everywhere, a
write mask per draw:

| Channel | Written by | What it is |
|---|---|---|
| R | the combine | the game's SSAO (compute, half size), upsampled: the ambient occlusion |
| G | the characters' maps (`1e26755d8cb22dc8`, `99e9ef57bd48daa9`, `3427a1dbefd5e02c`), then the combine | the three cascades (2 x 2 PCF), faded out between 80 and 160 m of view depth |
| B | the characters' maps only | the characters' contact shadow |
| A | the combine | a 12288 x 12288 static shadow map for the near 20-25 m, a far map past that: the static world, no characters |

The sun's light is multiplied by G, A and B; R is the ambient occlusion alone; the baked ambient is multiplied by A and B
too. Kokiri Forest's moving dappled light is not in the mask: it is a projected canopy texture inside the lighting
programs.

### The combine, found by what it does

The combine is another program in each kind of place: `d8180bd8c6ecc77b` (Kokiri Forest, Kakariko: R, G and A),
`590952439f58fc96` (Hyrule Field, Lake Hylia: R and G, no static map), `02ae25f1d5797f30` (inside the Deku Tree: R alone,
no sun shadow at all). So `mask_after_draw` takes the draw into an RGBA8 target of the scene's size that writes R with
blend MIN, and logs the program when it changes (`vk: rt mask: the mask's combine is program ...`). Whether it writes G
says whether the game shadows the sun here (`View::sun_shadows`): inside, the scene block's sun is still the last area's,
so no sun shadow is traced there.

### The pass

Three compute shaders at the scene's size: `rt_ao_trace.comp` (position and normal from the depth; 2 cosine-weighted AO
rays of 0.8 m for one texel of each 2 x 2 block a frame, a hit weighed `(1 - d/r)^0.5`; one sun ray inside a 0.5 degree
disc, up to 300 m; an AO ray the top level lets through is also marched against the depth buffer, for what only the
screen shows, its hit weighed 0.3), `rt_ao_temporal.comp` (reprojected history of up to 12 frames, rejected by depth,
bounded by the frame's neighbourhood) and `rt_ao_apply.comp` (two edge-aware a-trous steps, then the write). The AO's rays
leave the foliage out (grass doubled the darkness the game's SSAO gives it), and the written AO deepens deep occlusion as
`o + 1.5 o^2`: creases, corners and the floor under a table come out as dark as the game's SSAO has
them, or darker, while open walls and lightly covered ground stay as they were (a Kakariko house, where the SSAO is under
0.5: 0.27 against the SSAO's 0.34, 0.49 before).

The sun's rays ask the solid classes with a back-face rule (a back face within 0.25 m of the start is passed, since the
ray may start under the structure's ground) and the cards, foliage and falling leaves in a second query without it: a leaf
over a leaf, or over the ground, shows the ray its back (a falling leaf come down near the ground lost its shadow when its
back faced the ground).

What is written by default: R the traced AO in place of the SSAO (through the game's own SSAO image: below); A the traced sun shadow in place of the static map
(the two agree to the texel on walls and roofs; the traced one has no blur and no 25 m range); G the game's cascades with
native mesh shaders, the traced shadow too in compute mode (where the structure has the leaves); B the game's.

### Replacing the game's sun shadow

The traced sun shadow takes the place of the game's in every channel the sun goes through: the cascades', the static
shadow map's and the characters' (Link and the people are in the structure, skinned), so no caster is shadowed twice.
The plants are traced in both mesh modes (`foliage_traced()`: the scene's native capture, or
`RX_VK_MESH_SHADERS=compute`). The traced shadow takes the game's place at every distance; past the game's own shadow
(which ends near 120 m) the rays shadow far cliffs the game shows lit, which the fog hides in the picture.
The traced shadow is not handed back to the game's at any depth.

Which channel holds it follows the combine's write mask (`channels_default`): where the combine writes a (Kokiri Forest,
the Market: `0xb`), the traced shadow goes into a and g and b are one. Where it writes r and g alone (Hyrule Field and the
castle's drawbridge, `590952439f58fc96`, `0x3`: no static map), the area's lighting reads no a, so the traced shadow goes
into g and a is left as it is; with the foliage not in the top level, g takes the darker of the game's and the traced (the
cascades' foliage casters stay, and a shadow both have is not squared). Before, the shadow put in a was lost there and the
stone floor under the castle gatehouse came out sunlit (`gpu/vk/tests/rt/rt_scene_rules.cpp`).

The sun gate is a safety net for a broken structure, not a match for the game: every frame the sunlight of the
picture's texels nearer than 80 m is summed with the game's shadow and with the traced one,
and the game's own shadow comes back only if the traced one keeps under 25 % of the game's sunlight (it returns over
40 %), or over 125 % (back under 115 %). A switch needs eight frames in a row, is blended over ten, is not read across a
camera cut. When under 5 % of the game's picture is sunlit it is read only one way: the traced shadow lighting over a
twentieth of the picture more than the game's counts as 150 %, so the game's shadow stays. Inside the Temple of Time
the game keeps the sun out wholly and, before the remembered models, the structure had no roof over the hall: the rays lit 40 % of the
picture and the floor burnt white. A Kakariko house, Link's house and the Bombchu Bowling Alley look as with the rays
off either way. The log names its sums: `vk: rt mask: the traced
sun keeps N % of the game's sunlight here (eye ...): written` or `not written`.

Measured with the native mesh mode, one frame per view at 4K, share of the picture against the game's shadow (lost
shadow: the game shadows, the rays do not / the rays shadow where the game does not / the gate live):

| View | Lost shadow | Shadow the game lacks | Gate |
|---|---|---|---|
| Kokiri Forest spawn | 4.3 % (15.0 % before the native foliage capture) | 4.9 % | 99-100 %, written |
| Hyrule Field, the tunnel | 0.1 % | 1.0 % | no reading, written |
| Hyrule Field, the gorge exit | 0.9 % | 1.7 % | 92-93 %, written |
| Lost Woods | 2.4 % | 15.6 % (canopy and blade-on-blade shadow the cascades lack, Link's back away from the sun) | 63 %, written |
| Lake Hylia | 5.4 % | 1.4 % | 118 %, written |

The gate fired in none of the five. What is left is not a missing caster: at the Kokiri spawn it is scattered (the plants'
own leaf surfaces, where the cascades draw another level of detail; thin edge bands; parts of Link), at Lake Hylia a band
along one side of every shadow edge, where the game's blurred static map reaches further than the traced edge.

Open: the night (the moon's direction) and held items not checked; AO from the depth-derived normal is noisy on thin blades;
dynamic resolution and DLSS upscaling below the output size were not run. Without `VK_EXT_opacity_micromap` (or with
`RX_VK_RT_OMM=0`) the plain ray-query build of `rt_ao_trace.comp` runs: checked with `RX_VK_RT_OMM=0`, the cards then
whole triangles (Kokiri Forest's sun 92 % of the game's); a GPU without the extension was not tried.

### The AO in the game's SSAO image

The approach is from PR 815 by JayDeGoodz. The traced AO does not run beside the game's SSAO but in its place: the
game's SSAO (a generate and four blurs, compute: `171c34b219c9c1a5`, `de8569e5db7cab73`, `bf75a6300919b337` in Kokiri
Forest) is found by what it does, a compute dispatch writing one R8 storage image half the scene's size each way before
the frame's combine, and from the frame after the traced AO first went into its image its dispatches are left out
(`mask_ssao_stand_in`). Before the combine's draw (`mask_before_draw`) the AO alone runs its own trace, temporal and
a-trous chain, and `rt_ao_ssao.comp` averages it down into that image (each texel the mean of the 2 x 2 scene texels
that are not sky, deepened by `o + 1.5 o^2` as the mask's write does), so the combine's own upsample and blend take it as
the game's. The sun's part stays after the combine.

The AO row's steps, with the AO rays at 2 for Ultra:

| Step | Rays a texel | The AO's pass |
|---|---|---|
| Ultra | 2 | the scene's size |
| High | 1 | the scene's size |
| Medium | 2 | half the scene's size each way, the size of the game's SSAO image itself (with `AO_INTO_SSAO=0`, which writes the mask at its size: High's) |
| Low | 1 | half the scene's size each way |
| Off | none | the game's own SSAO runs |

The step is read every frame from the row; Ultra is the step when `RX_VK_RT` turns the AO on with the row at Off.

## Global illumination

### Where the game's ambient comes from

Every lit program (`1a8719e2daaab273` world, `b41334d638259d9e` characters, `a5f1042f8fc75223`, `43ec86f35fd937b9`, and
the mesh-shader programs `68642bb810ee3e7c`, `3b8c07f2eb4bb7d9`, `89ca750f9852b7ca`, `d8e59341cf4f629c`) ends its
diffuse ambient as `ambient = SH * occlusion + hemisphere(normal.y)`, then times the albedo. `SH` is baked: one
spherical-harmonics probe an object, filled by the game's CPU and read by object index. In play the hemisphere colours
(light block words 292..298) are about 1e-10: the ambient is the baked probe.

### The way in

`rt_gi_spirv.h` patches the fragment module's SPIR-V when its module is made, from the program cache or after a
translation in play (`vk_progcache.cpp`), at the sum it finds by its shape: `ambient = max(ambient * scale + added, 0)`,
two textures in descriptor set 1. Draws into the scene get the frame's results, any other target a white and a black
texel. The translator and its stamp are not touched, and the material's own albedo multiplies the result. Rejected:
adding over the lit colour (no albedo exists), an IR pass in the translator (every
cache prepared again), and overwriting the per-object probes (no per-pixel light).

### The pass

At half the scene's size, before the first lit draw: `rt_gi_trace.comp` (1 cosine-weighted ray a pixel, each a ray query
and a 16-step depth march, the nearer hit counting; a hit's light is the frame before's lit colour where it was on
screen, else a world-space cache of what that place shone with when last seen, a hashed grid of half-metre cells by
facing, 16 MB, forgotten over 30 s; back faces and misses bring nothing; rays reach 8 m; a hit within 15 cm of the ray's start, fading in by 30 cm, counts for neither light nor cover, so a clump such as hair cards or a fern's fronds does not light itself with its own sunlit colour), `rt_gi_temporal.comp` (32
frames; a pixel with under 3 frames of history, a character's hair above all, takes the mean of this frame's rays round it on the same surface, so a lone ray that escapes the hair's clump is not a bright speck), `rt_gi_atrous.comp` (4 steps of 3 x 3 taps), region means by blits, and `rt_gi_upsample.comp` to the scene's size (each of the four texels by its plane's nearness plus a floor of 0.02, so a pixel none of them fits, hair again, blends them rather than taking one at random). The lit
colour is kept before the fog's composite by `rt_gi_capture.comp`, so light bounces again over the frames. A hit's own
sun ray is traced only where neither the screen nor the cache knows the hit.

### Energy

The probe already holds the bounce the bake saw, so adding the rays' light counts it twice. Measured first: the light
added whole (+3 to +4 % outdoors), the covered share taken off the ambient (inside the Deku Tree -32 %: its probes are
baked with lights the rays cannot see), the light added less its regional mean (right in energy, and not visible). The
default chosen is a visible bounce that never darkens:

```
scale = clamp(1 + STRENGTH * (B / L - a), 1, 2.5)      B: the rays' light, a: the covered share,
added = ADD * (B - REPLACE * mean_region(B))   L: the same over the region round the pixel
```

with `STRENGTH` 1, `ADD` 2 and `REPLACE` 0. It counts part of the bounce twice by choice.

`ADD` and the ray length also follow the kind of place, told by the light mask's combine (`area_by_mask`): Kokiri Forest
and Kakariko (which shares Kokiri's combine) 2 / 8 m, Death Mountain Trail 2 / 8 m, Hyrule Field and Lake Hylia 2 / 12 m
(not tuned), interiors 1.5 / 8 m.

Measured (linear scene colour before the fog, red, off to on): Kokiri Forest +10.6 %, Kakariko's gate +5.1 %, Hyrule
Field's forest exit +7.9 %, Lake Hylia +0.2 % (open water), inside the Deku Tree +17 to +30 %, Dodongo's Cavern +27 %.
Nothing is darker; no leak under walls was seen. Screenshots cannot measure it: the auto exposure pulls a brighter
picture down.

Open: Link's house and the open Hyrule Field were not checked; a lamp raises its region's mean; dynamic resolution
remakes the images and loses the history; GI and AO were not tuned together (a strength below 1 if
both darken a crease too much).

## Lantern lights

Ported from #1151 (Drommedhar's emissive lights thread, GPL): bulbs first, then [a highlight on glossy surfaces](#the-highlight) and [glowing surfaces and windows](#glowing-surfaces-and-windows). The game bakes a lantern's glow into its lit programs and gives only some lanterns a lamp the lit programs
loop over; the rest have the bulb, a small unlit ball blended into the scene. The row makes that ball a light that lights and shadows its surroundings with a traced shadow ray.
Everything is on the replay thread, with the draws; the state is made the first time the row is on.

**Finding a bulb** (`vk_rt_emitters.cpp`, `rt_emitters_policy.h`). A draw into the scene's colour that is blended and has no texture or storage block is looked at
(`emitters::draw`, from `scene_note_draw`). Its fragment program is read once from its SPIR-V (`program_cache_stage_code`; `rt_emit_spirv.h`, with `rt_roles_*.h` under it, say what
the program emits with the lights off and what the emission depends on): an unlit program whose colour is the draw's own constant words, nothing from a texture, a vertex
or a pixel, is folded with them (`rt_emit_eval.h`, `vk_rt_emit.cpp unlit_of`). The mesh must be small (at most 512 triangles, its bounds' radius at most 0.5 m). Its place is the
centre of its bounds through the object block's matrix (`ubo[0][1]`, words 0 to 11; the origin the lit programs add, words 16 to 18, is not the bulb's), its colour
the program's rgb times the blend's weight (1 for source factor one, alpha for source alpha). A weighted colour under 0.05 is a lantern that is out: no light (by day the same
ball is 0.16, at night 6.7), and a held light whose draw now gives that is let go.

**The light.** A sphere in the game's lamp units: radius 15 cm (larger where the colour would pass 100, keeping the far field), range where its irradiance C R^2 / d^2 falls to
0.02 of a unit lamp, at most 30 m, the window `(1 - (d / range)^4)^2` the game's own lamps use, and the colour times 0.328, chosen by eye at the Market's door. Lights are held
by place (5 cm) for the area: let go when the camera jumps more than 30 m between two scene frames (`emitters::camera`, from `scene_tlas`) or 120 frames pass with no scene. At most 1024. A small
unlit blend drawn in fewer than 45 distinct frames is a particle's (an ember: its place changes, so does its key) and is let go when its draw ends. A new light fades in over
0.5 s.

**The grid** (`rt_light_grid.h`, `vk_rt_lights.cpp`, `shaders/rt_lights.glsl`). The lights are entered into a world hash grid of 8 m cells, 24 lights a cell at most (a cell keeps the lights with
the most irradiance at its centre, ties by key, so the choice does not depend on the camera), built on the CPU only when the set of lights changes (a light added, let go, moved more
than 1 cm, or its range grown) and uploaded with `vkCmdUpdateBuffer`; the fades and the gain rewrite the colours alone. A pixel finds the cell of its world position and walks that cell's lights.

**Lanterns that have a game lamp** (`rt_lamp_match.h`, `vk_rt_emitters.cpp read_lamps`). The lit programs light every lamp of the game's light table themselves, so a bulb that has such a lamp
would be lit twice. Every lit draw into the scene binds that table (storage buffer 1, 98368 bytes, the same one the lamp shadows read); the first lit draw of a frame reads its first 256
records (type 100 a point lamp, 1 a spot; word 11 one over the range, words 12 to 14 the place; a record with no colour, no range or a number that is not finite is no lamp). A bulb with a
lamp within 0.6 m (`kReach`) is the lamp's own bulb: its light is taken out of the set the light grid is made from (`without_lamped`, in the once-a-frame update, so the 0.5 s fade takes it
out). The game keeps only the lamps nearest the camera in its table, so the match is kept for 60 frames after the lamp leaves it (a lantern at the edge does not blink between the two lights), the
last non-empty list stands for 30 frames when a frame reads none, and another area forgets all of it. A lantern whose lamp is not in the table (too far for the game) is ours alone.
The status line says how many lamps the last table had and how many lights were left out; `RX_VK_RT_LOG=1` tells the first ones. The match reach, not the table's layout, is a guess from #1151
(its `kLampMatch`); the layout is the lamp shadows'.

**In the picture** (`vk_rt_di.cpp`, `shaders/rt_di.comp`, `rt_di_up.comp`). The lit programs compute `ambient * scale + added`, times the albedo (`rt_gi_spirv.h`), so the way in is
global illumination's added image. At the end of GI's `compute` (`di::inject`), after its upsample and before the first lit draw samples the image:

1. `rt_di.comp` runs at half the scene's size: per texel the world place and a flat normal from the scene's depth, the lights of its cell, each `rt_light_radiance` times one hard-shadow
   ray query (starting at a bias off the surface, stopping short of the light by its radius and 0.1 m, the first hit blocks), summed and times pi (`kInjectScale`: a white surface
   has the light's colour where it faces it). Builds for opacity micromaps, for the cut-outs' baked bits, and plain, as the AO's.
2. `rt_di_up.comp` takes the term to the scene's size by the plane-aware weights of `rt_gi_upsample.comp` and ADDS it into the added image. Because it runs after GI's filters the
   shadows are not blurred.

The added image is made the first time the row is on even when GI's own added strength is 0 (`di::wants_added`); with that strength 0 the term is alone in it, and it is cleared when the
row goes off.

**Limits.** It shows only in the lit programs global illumination patches, so it needs the GI row on (the mode bit is dropped without it, `live_mode`). The normal is the depth's (no
normal maps), the pass itself has no specular ([the highlight](#the-highlight) is the reflections' lookup's), and the light is added to the baked glow the game already draws around a lantern: the two double, which the 0.328 gain is chosen against. A lantern out of view is not drawn, so it is not a light until it has been seen. The passes of this port (rebuilt from #1151's, which ran there) have not run in the game yet.

### The highlight

The lit programs light the game's own lamps with a specular term; the lanterns' lights (the bulbs, the panes) are not in the game's lamp table, so they gave nothing of the kind, and the pass above is depth only, with no
roughness, multiplied by the albedo. The roughness exists in the lit fragment stage, so the highlight is made there, in the reflections' lookup (`shaders/rt_refl_lookup.frag rt_refl_lamps`, linked by
`rt_refl_spirv.h` into the same lit modules, so it needs the reflections row as well as the lantern lights and global illumination). Every lit program ends with `specular = textureLod(cube, r, roughness * L[388])`;
the lookup is given `r` (the reflection vector, normal map and all) and the roughness, and what it leaves in its result is weighed by the game's environment BRDF, F0 and occlusion as the cube's was. After the traced
answer (or the game's own lookup, where the roughness is past the reflection's limit) it adds, for each light of the grid cell of the pixel (at most 24):

- the irradiance E = pi times the light's colour times its attenuation (the units of the diffuse pass: a white surface has the light's colour where it faces it, `kInjectScale`), times
- the mirror lobe D / 4 (`rt_lights_policy.h lobe`; the shader has the same arithmetic): GGX's D at the half angle between the reflection vector and the way to the light (cos^2 = (1 + r.l) / 2), with alpha = roughness^2 (at
  least 0.02) widened by the light's size over twice its distance (Karis: a mirror shows the light's disc, not a point) and the energy kept, (alpha / alpha')^2. This is what a prefiltered cube would hold in `r`'s
  direction for a point light of irradiance E (the lobe integrates to 1 over the directions: `gpu/vk/tests/rt/rt_lights.cpp`), so the game's F0 (0.04 for a dielectric, the material's for armour and water) weighs it right,
- a soft horizon on the shading normal, taken as the half vector of the view and the reflection (so the normal map is in it): nothing from a light behind the surface,
- one shadow ray (the diffuse pass' start and stop), for each light that gives more than 0.002 and at most three a pixel (a fourth gives none): a blocked light is taken out whole (`kLampBlocked`).

The sum is brought to the lookup's own scale (decoded as `rgb * pow(a, k) * s`: divided by it), bounded (`kLampMost`, 64 over s), and added to `rt_refl_out`. A gem's sphere-map lookup (the rupees) gets none: its scale is
the map's. The grid is the lights' pass' buffer, bound as binding 8 of the lookup's set (the set has nine bindings now, `rt_refl_spirv.h kBindings`); `vk_rt_refl.cpp lamp_grid` brings it up to date at the frame's first lit
draw, null (and the frame block's `lamp.x` 0, so nothing is read) when the row is off, the grid is empty or `RX_VK_RT_LANTERN_SPEC=0`. Not measured in the game: the gain (`kLampGain` 1.0: the lights' own
irradiance) and the units are from the arithmetic, not by eye. `RX_VK_RT_LOG=1` says once when it is on, and every 600 frames how many frames had the grid bound.
The cost is a hash lookup a lit pixel in the reflections' lookup, and up to three shadow rays where a light gives anything; none where the grid has no cell.

### Glowing surfaces and windows

Ported from #1151 (GPL; its `rt_emit_islands.h`, `make_pane`, the glow classes of `lit_of`), the CPU side of its pane lights, without its path mode, the measured glass set and the pictures that measure
what is behind a window. A lit draw into the scene (it binds the game's light table: the same hook that reads the lamps) whose fragment program is read once from its SPIR-V (`vk_rt_emit.cpp lit_of`, one lit program a
frame: a lit program's graph is large; `RX_VK_RT_LOG=1` times each read) and says it emits with the lights off (`rt_emit_spirv.h`: verdict emits) is looked at when its emission is **solid** (a material word
switches it off and nothing per pixel is in it) or **view** (a window: a rim by the view's angle, or the front-facing flag alone, gated by the draw's intensity and the frame's emission scale: `front_only_screen`).
Its colour is the glow folded with the draw's words, the texture taken as 1 (an upper bound, said so in the log); a colour of exactly white is the colour table's neutral entry and no glow. Characters (skinned draws,
placed by their bones) and blended lit draws are left out.

The draw's triangles are read once through the object block's matrix and the origin the lit programs add (`emit::triangles_of`, at most 4096 triangles, one new draw a frame; the shapes are cached by the geometry's key,
`emit::geometry_key`), split into islands of connected triangles that group when their boxes lie within a quarter of the larger one's half diagonal (`rt_emit_islands.h`: a window of several fields is one shape). A shape
is a **pane** when its area is 0.04 to 400 m2, it has at most 1024 triangles and its area-weighted normals mostly agree (`|sum| / area >= 0.6`: a lantern's glass, a crystal, a box are not flat, are no light, and are counted
as "not flat" and told with the log); a **window** (view dependent) must be flatter (0.95) and not brighter than 16 (the games' windows' 47 of one program is a lantern's glass, not one).

The light is an **area light** (`rt_lights_policy.h`: record 48 bytes, the normal and the area after the sphere's 32; an area of 0 is a sphere): colour L = the folded colour times 0.5 (`kPaneShare`; the texture's mean is not
known), attenuation `window * |cos| * A / (pi d^2 + A)` where cos is between the normal and the way from the light to the point: L at the surface, `L A cos / (pi d^2)` from afar, the same units as the bulbs' (colour times attenuation
is the irradiance over pi). It lights BOTH sides (the winding of the game's meshes is not trusted; a window lights a room and, at night, the street), its range is where the attenuated colour has fallen to 0.02, at most 30 m,
its shadow rays stop 0.3 m short of its centre (its own glass is in the scene), and the bulbs' gain 0.328 is not on it (`kPaneGain` 1: that gain was chosen against a bulb's baked glow, which a pane has not). Panes are
held by place (0.5 m cells: the glass and its inner layer are one window), for the area like the bulbs, and are let go when their draw gives a dim colour (the time of day). A pane within its own bounds and 0.3 m of a bulb
is the bulb's glass, which the bulb lights: left out of the grid (`without_covered`, in the once-a-frame update). The grid's ranking by a cell's irradiance weighs a pane by its area.
Everything else is the bulbs': the grid, the diffuse pass with its shadow ray, the highlight.

**Not ported from #1151.** Flames (torches, campfires): #1151 reads the flip-book sprites' vertex stage with a SPIR-V interpreter (`rt_spv_vm.h`, which "has not run on a real draw") and measures the flame's texture on the
GPU (`rt_flame_*.h`, `rt_flame_measure.comp`), and which draws are flames is a list of programs it measured in the game; without the game to say which draws those are, nor what a flame's coverage is, that would be a
guess in each of its parts, so there are none here: the bulbs' lanterns, the panes and the baked glow are what lights a torch's room. Panes the game draws as glass with no glow of its own (the temple's windows: #1151 finds them by
the colour behind them in the picture, a pass of its own measured on the GPU), closed glowing objects as spheres (`kGlass`), the path mode's emissive triangle lists, the control file's live words. Per-light visibility in
the game's lamp loop: the loop is the game's own program; the lamp shadows (above) remain a screen-space pass over its result.

**Diagnostics (of all the lantern lights).** `RX_VK_RT_LOG=1`: every 600 frames the bulb draws looked at, the lights made, merged and let go, the draws refused by reason, the lights held and the brightest, the
grid (cells, the most in a cell, overflows, rebuilds and their time), the pass's status line (`vk: rt lanterns:` and `vk: rt di:`), and the first 64 new lights in full (a pane's with its normal and area). Glowing surfaces: the status line
says how many lit draws of a glowing program, how many shapes' triangles were read or came from the cache, how many draws waited and how many panes a bulb covered; the first glowing programs are told once
(`a lit program that glows by its own words is drawn: program ..., solid | depends on the view`), the first lit programs' read times (`vk: rt emit: lit program ... read in ... ms`, with the slowest and the total; the
refusals by verdict, among them "not flat"), and the first glowing shapes that are no pane (`a glowing shape is no pane`). The highlight: `vk: rt refl: the lantern lights' highlight is on` once, then every 600 frames the frames that had the grid.
Nothing is tuned by a switch: the numbers are constants of `rt_emitters_policy.h`, `rt_light_grid.h` and `rt_di_policy.h`.

## Lamp shadows

The game lights the lamps nearby (a village's lanterns are spot lights, torches and the fairy point lights) from a table of
lights with no shadow for any. Ported from #2755's lamp loop, `vk_rt_lamps.cpp` with `shaders/rt_lamps.comp`.

**The lights.** Every lit draw binds the fragment stage's storage buffer 1 (98368 bytes, 96 bytes a light) and the 0x4240 byte
light block (a uniform buffer, the one `probe_light_block` in `vk_rt_gi.cpp` logs: its float at 0x380 is the exposure). The
lamps are read on the replay thread from the first lit draw of a frame into the scene, as the submission had them
(`memory_read_as_submitted`), so no program is keyed. A record in floats: [4] the kind (100 a point light, 1 a spot; others
skipped), [8..10] colour (times the exposure), [11] one over the reach, [12..14] place, [15] and [19] a spot's cone's inner and
outer cosines, [16..18] the falloff's terms, [20..22] its direction, [23] the cone's power, [25] the near distance (a point
light's radius). The 8 whose reach ends nearest the camera (none beyond 60 units) are taken. The table reads empty for some
frames; the last list with a light in it stands for 30 frames.

**The pass.** Once a frame, at the scene's size, after the last lit draw and before the fog's composite (the program
`1a7482c0ec9991ea`; a map with no fog: the first draw to another target after the lit ones, as GI's capture): one ray query
per lamp the light reaches, per pixel, cut-outs by alpha as the AO's (opacity micromaps, or the baked bits, `rt_alpha.glsl`).
The ray goes from the pixel's surface to a point of the lamp's size (half a point light's radius, 0.04 for a spot, another
point each frame) and stops short of it (the size, at least 0.1; half a unit for a spot) so a lantern's housing does not shadow
itself. Solid geometry culls back faces; cards and foliage are asked apart, two-sided. A character's own skin within 0.12 units
does not shadow it. Where a ray is stopped, `light_fall` (the game's own falloff, copied from the lighting shader) times the
lamp's colour is taken out of the lit colour (B10G11R11 or RGBA16F, linear: [HDR](#hdr)) through an albedo guess: the lit colour's hue at the level of
the surface's material (the mean of its texture, `scene_materials`, from a ray straight down), never more than nine tenths of
what is there. The darkness is therefore an estimate; the real thing would be a visibility the game's lighting shaders take.

**Over frames.** One ray a lamp a pixel is noisy: the result is joined with the frame before's through its view-projection
(an RGBA16F history at the scene's size, ping-pong, made when the row is first on and kept; dropped on a cut, `View::cut_epoch`: the camera jumped over 3 m, frames were missed, or `history_epoch` moved (the rows, the scene's format with Native HDR, an area's static shadow map drawn again, a save's reload in the same place included),
or after a gap of frames; a pixel whose depth there was another surface's takes this frame alone), faster when a lamp moved
(the fairy), and the apply pass averages the 3 x 3 neighbours at the pixel's depth. 4K costs two full-size dispatches and
133 MB of images; no measurement yet (the pass has not run in the game when this was written).

**Known limits.** The normal is the depth's, so a lamp's cosine on a curved surface is faceted; a moving lamp ghosts for a
frame or two; lamps beyond the nearest eight, and any that read as none, give no shadow; a skinned character's smooth normals are not used.

## Reflections

### The specular environment lookup

Every lit program, the water's too, ends with two lookups of one environment cube the game renders each frame (sky and
far terrain only): a diffuse one at a fixed blurry level, and the specular one
`textureLod(cube, r, roughness * L[388])`, where `r` is the world reflection vector of the pixel's own shading normal
(normal map included) and `L[388]` the cube's blurriest level. The result is weighed after by the game's analytic
environment BRDF, `F0` (the constant 0.04 in the world, character and mesh-shader programs; a material value in the
water's and the armour's), the mask's occlusion and the area's scale. There is no screen-space or planar reflection.

### The way in

The water is drawn after the fog and is not in the depth pre-pass, so nothing before the lighting knows its surface.
The ray is therefore traced inside the lit programs: `rt_refl_spirv.h` links `rt_refl_lookup.frag` into each fragment
module with that lookup and calls it with the lookup's result, direction and roughness; what it returns stands in the
cube's place, and the game weighs it as before. Of 44,709 fragment modules in a program cache, 21,319 get it (about 24
KB larger each); 71 checked with `spirv-val`, none invalid. The descriptor set is 1, or 2 after GI's.

A hit is lit from the structure alone: its instance's mean albedo lit by the sun (one shadow ray) and the ambient, by its
own face's normal where the device has position fetch, plus its material's own light where the scene's emission block
has one (the lanterns); a miss keeps the game's cube. A hit within 0.1 m (and 0.004 m a
metre of the pixel's distance) of the ray's start fades to the game's lookup, so a grazing ray does not draw a floor's own
rims and seams . A hit lit flat is no brighter than 1.5 times the kept picture's light
around its place (a coarse level of it): lit by the whole picture's mean, a sun-facing
pebble at the shaded edge of the Kokiri stream came out white under the bright canopy. The bound is on the light a hit
takes; its own glow (a lantern's) is added after it. A hit on a material that lights itself (a glow record, or a tinted
program such as a rupee's, marked in the emissions' block) takes its colour from the kept picture where its place was
drawn at its depth, as a screen-space hit would, so a lantern or a rupee reflects as bright as the game draws it
; off the picture it is lit flat. There are no screen-space hits, so
nothing that exists only on screen (Navi's glow, particles, a lamp's halo) shows in a reflection, and a hit does not
change as it leaves the screen. The frame before's picture (kept after the fog's composite by `rt_refl_capture.comp`)
only sets the light level of a hit.

A gem has no environment lookup to replace: the rupees' program (`a5ab9e9efb5f0553`) adds `c5[106]` x 30 x a sphere map
(a grey texture with a white, colour-fringed highlight, looked up where the view-space normal points) to its lit sum.
The linker finds that lookup by its red, green and blue each multiplied by the float 30 (2 of 1,545 programs in a cache:
the rupees' and `e2bb45349c57c184`) and calls `rt_refl_sheen` after it: one mirror ray off the facet (its normal from the
neighbouring pixels' places), its light brought to the map's scale so that the scene's middle light (the kept picture's
level times 0.3) comes out as the map's mean (its last level, sampled beside the texel). A miss keeps the game's texel.
Measured over a close rupee, the average brightness of the gem stays within 3 % (0.590 against 0.574, 0.509 against 0.508)
and the frame within the timing's noise (17.90 ms against 17.84). The traced sheen takes the whole of the
texel's place (gain 1, the map's own colour tinting it fully).

Programs are told apart by how they weigh the lookup: a fixed `F0` of 0.04 traces under roughness 0.35 (fading from
0.21), one ray; an `F0` from the material (water, armour, but also cloth) traces under 0.65 (these are the
Medium step of the Graphics tab's **Reflections: max roughness** row: Low 0.2 and 0.2, High 0.5 and 0.65, Max 1 and 1;
it applies at once). The guards' plates take the ground at 0.65, hardly at 0.5 and not at 0.35, so Medium keeps 0.65
for the class although it also traces banners, bunting and tunics with 2 rays for nothing visible: 1.5 ms of the
reflections' 3.3 at the Market's gate (6.28 ms a frame for the pass against 4.78 at 0.35); Low drops the class to 0.2.
It traces with 2 rays over the cone
from roughness 0.2. The dither is fixed to the pixel, so nothing changes frame to frame by itself. Neighbours share their
rays through quad subgroup swaps (the 2 x 2 quad): for the material-`F0` class each pixel traces 2
rays and the 2 x 2 quad averages them, which smooths rough armour without a temporal filter (as steady frame to frame as
the game's own on Kakariko's guard), and a single-ray pixel takes the quad leader's answer when they are on the same
surface and its vector is within two pixels' angle of the leader's (more on a rough surface, by half its blur lobe), so
rippled water traces every pixel instead of drawing 2 x 2 tiles. Only a live neighbour is shared with, as the quad's
ballot says: the game's cut-outs demote and return before their lighting, and what a swap reads from such a lane is
undefined (`gpu/vk/tests/rt/rt_refl_quad_live.cpp`). The lookup's globals have no initializers: glslang puts those in main(),
which the link leaves out, and `rt_refl_gem` read undefined in the game's modules let the driver's optimizer turn the
cut-outs white, spread by the kept picture over the whole lit scene (castle-gate); the linker refuses a lookup whose main()
does more than call (`gpu/vk/tests/rt/rt_refl_lookup_main.cpp`). A device without quad and ballot operations in fragment shaders gets no reflections (the log says so). Without opacity
micromaps the rays leave the cut classes out (mask `0x85` in place of `0x97`), as GI does.

Shown: ten water surfaces (Lake Hylia, Zora's River, Zora's Fountain, Zora's Domain's pool, the Market's fountain,
Kokiri Forest's pond and stream, Gerudo Valley's stream, the Castle moat, Hyrule Field's river), Kakariko's guard's plate
armour (2 rays a pixel: 1 blotched the plate), and the Market's shop windows, which take the street and the shop fronts
(faint head-on, as glass is). On rough ground nothing changes measurably.

Open: textured hits off the picture (one tone an instance); a single leaf's or fence's outline in rippled water; the
material-`F0` class also takes cloth; the Temple of Time not reached yet. A debug
picture (`RX_VK_RT_DEBUG=refl...`) links a build that stores from every lit pixel and is much slower: never time a run
started with one.

## HDR

The HDR row's three settings (the hdr system mod, `game/mods/hdr`) and what the parts see:

- **Off** and **Expanded** keep the game's scene buffer, B10G11R11. Expanded changes only what is done with the finished
  picture at the present (its white at the paper white, its highlights up to the peak): nothing a part reads or writes.
- **Native**, with the PsychoV35 tone mapper and an HDR display, makes the scene buffer RGBA16F ([architecture](architecture.md),
  "The scene buffer's format is the host's"; `settings/options.h scene_rgba16f`). The curve patch changes only the game's scene
  mapping programs, which run after every part: the scene holds the same linear light either way, past 1 included (B10G11R11
  holds up to 65000 too). Nothing a part keeps is clamped to 1: the kept pictures are RGBA16F under their own ceilings (a
  NaN black), the histories and the denoisers work on RGBA16F images of their own, and the GI scale and the lamps' share are
  ratios.

Every part takes the scene's colour through `rt::scene_format` (`gpu/vk/rt_scene_format.h`): B10G11R11 always, RGBA16F
only while the host says the scene buffer is one (the game draws other RGBA16F targets). The draws into the scene, the
frame's view and each part's lit target are found by it. A pass that writes the scene through a storage image has a build
for each format (`shaders/rt_scene_format.glsl`, the define `SCENE_RGBA16F`; the recipes' `*_rgba_comp`): the lamps' rays
and their apply, GI's and the reflections' debug pictures, the scene's debug picture. Its build is picked by the target's
own format at each run, both kept once made, so turning the HDR row while the game runs takes the other build as soon as
the game's targets are made again; until then a target of the old format is still taken, or (RGBA16F with Native turned
off) left alone, the parts skipping that frame as for any target they do not know. What these passes write keeps the
scene's alpha and is never below zero (B10G11R11 holds no negative; RGBA16F would). `RX_VK_RT_LOG=1` logs the format:
`rt gi: the lit colour kept from a RGBA16F (Native HDR) scene`, `rt refl: status: ... kept: kept (RGBA16F scene)`,
`rt lamps: frame N: WxH RGBA16F`. `gpu/vk/tests/rt/rt_scene_format.cpp` checks the choice and that no part asks for B10G11R11
itself.

The upscalers and frame generation take the RGBA16F scene as before ([the RGBA16F scene](upscalers.md#the-rgba16f-scene)): the parts
run before them and leave the scene's format as it is.

## Cost

GPU time a frame, 4K scene with DLAA, RTX 5090, `RX_VK_PASS_TIMING=1` and the log's GPU time line:

| Part | Cost | Where |
|---|---|---|
| The structure | 0.4-0.6 ms (CPU: 0.5-0.6 ms in `scene_tlas`) | Kokiri Forest |
| `RX_VK_MESH_SHADERS=compute` itself, ray tracing or not | +1.3 ms (8.8 to 10.1 ms) | Kokiri Forest |
| AO and sun shadows | 1.2-1.4 ms native mesh shaders, about 2 ms in compute mode; 365 MB of images | Kokiri Forest |
| GI | 0.94 ms of passes (1 ray, 3 x 3 filter; 1.4 ms with 2 rays and 5 x 5); +1.9 ms on the frame with the structure at the old settings | Kokiri Forest |
| Reflections | +1.6-1.8 ms; +0.8-1.0 ms | Lake Hylia; Kakariko and the Market |
| Lantern lights | not measured (a half-size pass of one ray a light in the pixel's cell, a plane-aware upsample) | |
| AO (Ultra), sun shadows, GI and reflections (Max) together | +8.5 ms (the GPU's 8.7-9.3 ms a frame to 17.3-17.4 ms; 60 to 39.8 fps) | Kokiri Forest |

The reflections run inside the game's lit passes, so the pass report cannot name them apart.

### Reading a frame's cost: `RX_VK_RT_LOG=1`

With `RX_VK_RT_LOG=1` every ray tracing pass is bracketed by two timestamps (`vk_rt_gpu_time.h`: a ring of eight frames of queries, read back
two or more frames later without waiting, the first call of a frame resets its slot on the host) and every 600 timed frames one line says, by
pass, the GPU ms a frame, calls a frame and ms a call: `vk: rt gpu: ... [rt scene: bottom levels built ...], [in:rt scene: top level ...], [rt mask: rays ...], [rt gi: ...]`.
Every `GprofSpan` labelled `rt ...` is in it (`rt mask:`, `rt gi:`, `rt refl:`, `rt lamps:`, `rt di:`), and the scene's own `rt scene:` spans:
`bottom levels built` (the builds alone), `top level` (`top level (kept)` when the frame before's stood), `skinning`, `terrain`, `cutouts' opacity`,
`micromaps`. A span inside another is marked `in:`; "the outer passes ... in all" sums the others. `vk: rt cpu:` lines give the CPU
a frame in `scene_tlas` and in the bottom levels' `as_build` recording. A timestamp waits for what is before it (ALL_COMMANDS), so a pass is read
as alone on the GPU; the sum of the lines is close to, but not exactly, what the frame loses. A frame whose ring slot is still unread goes untimed (counted on the line).

What costs less than it did:

| Change | Saves | When |
|---|---|---|
| The top level kept (`RX_VK_RT_TLAS_REUSE`) | the top level's build (0.4-0.6 ms on a 5090) and its instance upload (the line `the top level of the frame before stood in N % of the frames`) | the same instances byte for byte and no bottom level built: a pause, the menu, a still scene with no skinned character and no wind-moved mesh |
| Acceleration structures freed with every row off (`scene_idle`) | the bottom levels (up to an eighth of the video memory), the top level, the instances, the scratch (64-192 MB), after 900 presents with the rows off (nothing, not even the sweep, on a run that never turned a row on) | the rows off in the menu; built again, within the frame's budget, when a row goes on |

Left as they are, with the reason: the top level is not updated in place (the instances' order changes frame to frame as draws come and go, which
would leave a poor tree and slower rays); bottom levels are not compacted (a memory saving for a second build and a readback, with the builds
already spread by the 400000-triangle budget); builds are not on a compute or transfer queue (they share the frame's full barriers and one
command buffer's recording order, and the passes after need them at once).

## Switches

| Switch | What it does |
|---|---|
| `RX_VK_RT=<bits>` | 1 AO, 2 sun shadows, 4 GI, 8 reflections, 16 lamp shadows, 32 lantern lights (needs 4); over the Graphics tab's rows. Read once |
| `RX_VK_MESH_SHADERS=compute` | the mesh-shader foliage in the structure (the `mesh_program_path` setting, [switches](switches.md)) |
| `RX_VK_RT_DEBUG=<view>` | a debug picture instead of a part's result. Scene: `tlas` (agreement with the game's depth), `tlasn`, `tlasd`, `tlasi`, `tlasf` (front faces), `tlasm` (materials), `tlase` (emission over the materials dimmed to a fifth), `tlasg` (hit normals), `tlass` / `tlasu` (what covers a point towards the sun / straight up). Mask: `worldpos`, `normal`, `depth`, `ao`, `shadow`, `ao_raw`, `shadow_raw`, `count`, `mask_r` to `mask_a`. GI: `gi`, `gi_raw`, `gi_normal`, `gi_frames`, `gi_hits`, `gi_scale`, `gi_added`. Reflections: `refl`, `reflr` (roughness), `reflh` (hit kinds), `reflw` (share), `reflt`, `refln`, `reflv` |
| `RX_VK_RT_LANTERNS=0` | the lantern lights never made, whatever the row or bit 32 say |
| `RX_VK_RT_LANTERN_SPEC=0` | no highlight from the lantern lights on glossy surfaces (the lights stay diffuse; the highlight needs bit 8, the reflections, as well) |
| `RX_VK_RT_LOG=1` | the parts' extra status and probe lines: the sun gate's share every 120 frames, the light blocks, the alpha census, and once (the 200th frame with a scene) every candidate draw the scene part met; and every 600 frames each pass's GPU time ([Cost](#cost)) |
| `RX_VK_RT_TLAS_REUSE=0` | the top level built every frame (by default a frame with the same instances as the frame before and no bottom level built keeps the top level it has) |
| `RX_VK_RT_MESH=0` | no mesh-shader draws in the top level at all (the grass, the ferns, the foliage the cascades draw): the sun's shadow then keeps the game's cascades for them (`foliage_traced` in `vk_rt_mask.cpp`) |
| `RX_VK_RT_NATIVE_MESH=0` | natively drawn mesh-shader draws not captured through their compute fallback |
| `RX_VK_RT_XFB=0` | the cascades' transform feedback capture off (on by default: the Lost Woods' falling leaves in) |
| `RX_VK_RT_REFIT=0` | every skinned bottom level built in full every frame (by default refitted between full builds, one every 16 frames) |
| `RX_VK_RT_REMEMBER=0` | static models out of the camera's view not kept as casters (interiors lose their roofs) |
| `RX_VK_RT_ALPHA=0` | on a device with no opacity micromaps, the cut-outs' opacity is not baked into a buffer (the micromaps' bake, level 4 or 5) and tested in the rays' candidate loop: fences, plant cards and leaves then stay whole triangles. On by default. Terrain holes stay whole triangles: [Cut-outs without micromaps](#cut-outs-without-micromaps) |
| `RX_VK_RT_OMM=0`, `RX_VK_RT_FETCH=0` | no micromaps (cut-outs are whole triangles, or baked bits), no position fetch |
| `RX_VK_RT_FETCH=1` | position fetch on where it is off by default (AMD's Windows driver with the proprietary shader compiler: forcing it can lose the device on a capable card, as GI's and the reflections' fetch shaders did on the reported RX 6900 XT, #3625) |
| `RX_VK_RT_BLAS_MB=<n>`, `RX_VK_RT_SCRATCH_MB=<n>` | the memory the card decides: the bottom levels kept (an eighth of the video memory, 768 to 4096 MB), the acceleration structure builds' scratch (64 MB with mesh shaders, 192 without) |

Every other number of the ray tracing (the AO's radius and rays, the sun's softness and gate, the history and filter lengths, GI's strength and
reach, the reflections' roughness limits, the arenas' sizes) is a named constant at the top of its part's `.cpp` file: the part's head says what it does.
The AO's quality and the reflections' roughness limit are the Ray-traced ambient occlusion and Reflections max roughness rows.

## Cut-outs without micromaps

With `RX_VK_RT_ALPHA` on (the default), on a device without `VK_EXT_opacity_micromap`, the alpha-tested models' (the cut family of `rt_scene_cut.comp`) opacity is baked
by that same shader into a buffer of ours (`vk_rt_hit.cpp`; 4^level bits a triangle, set: opaque) instead of a micromap. Their instances are
`FORCE_NO_OPAQUE`, the rays of the `ALPHA` shader builds (`ALPHA` variants in `gpu/vk/shaders/recipes.toml`'s `builtin`, `rt_alpha.glsl`) have no Opaque flag, and each candidate hit is
confirmed where the micro-triangle its barycentrics fall in is opaque (`rt_hit::micro_of`, the inverse of the micromap's order, proven in
`gpu/vk/tests/rt/rt_hit.cpp`), passed over where it is not; past 64 candidates the rest are confirmed (a sun ray through a canopy of cards meets dozens: at 24
the canopy went dark where the cards lay thick). The instance's number in the top level keys a 16-byte
table. The reflection lookup gets two more bindings (6, 7) in its set, and the lamp shadows' function two (2, 3) in its own.

What has bits, and at what level:

| Instances | Bits | Level |
|---|---|---|
| static cut-outs (`kCutout`: the cut family of attribute 8) | per (geometry, coordinates, texture, threshold) | 5 for a draw of up to 4096 triangles while the arena is under 5/8 full, else 4 |
| the camera's mesh cards (`kFoliage`) and the cascades' (`kCascade`), captured or kept from a frame before | per draw, kept as long as the draw is seen; at each capture the GPU hashes the cards' texture coordinates and layer (`rt_hit_uvhash.comp`) and bakes again only when they, the triangle count, the texture, the threshold or the level changed (and every 600 frames), so a still scene bakes next to nothing; a draw baked again on most captures (the records' order or the culled set changes) is "churning" and is baked at level 4 | level 5 (4^5 = 1024 micro-triangles a triangle, the micromaps' own is 3 = 64), a coarser one when the arena has no room |
| skinned cut-outs (hair, straps) | per draw, as the static ones: their triangles and coordinates are the model's, whatever the pose, and the bottom level is built from the draw's own index buffer | as the static ones |

Not covered, whole triangles as before: terrain holes; cut-out families whose attribute 8 `cut_note` does not read (and skinned programs whose coordinates
are not attribute 8 in the family's layout); mesh draws of the static shadow map (they are the solid world's: the trunks and rocks, and their cards, where
any, are cut by micromaps alone); a cascade's instanced draws and those of a position format the scene does not take (left out of the top level
altogether: no shadow from them). The alpha texture is the first 2D (array) texture of the fragment stage by constant buffer offset, as the micromaps' rule has
it; where a program's discard compares another texture, or a channel other than `a`, the bits are of the wrong one (not seen in
Drommedhar's census of the Market: the cut-outs' alpha texture is their colour texture).

With `RX_VK_RT_LOG=1`, every 600 frames, `vk: rt alpha census:` says, for each class of instance (opaque, cutout, skinned, cascade, foliage,
late, blocker, caster; a frame's mean), how many were placed and how many of them had bits, and for the rest why: `not in the cut family`,
`no texture yet`, `waiting` (the frame's budget of bakes), `arena full`, `not baked`, `solid mesh` (a mesh draw that is not cards), `static map's`. A second line
says the triangles and micro-triangles baked in those frames (cut-outs, mesh cards) and the arena's fill. The scene's own line's "cut by a micromap" counts
the mesh draws captured (not kept) this frame that have cards, not the instances with bits.
