/* (longshot, macOS arm64) The kernels are written for x86-64 (SSE2 and up). On another architecture they are not
   compiled: the cloth stays the game's own translated code (lib.rs read_mode is Off there), and these stand-ins, which
   nothing calls, only let the crate link. */
#include <stdlib.h>
#include "cloth_aabb.h"
#include "cloth_anchor.h"
#include "cloth_bend.h"
#include "cloth_bend_link.h"
#include "cloth_bones.h"
#include "cloth_capsule.h"
#include "cloth_cull.h"
#include "cloth_link.h"
#include "cloth_matrices.h"
#include "cloth_skin.h"
#include "cloth_sphere.h"
#include "cloth_tether.h"
#include "cloth_verlet.h"

extern "C" {
void cloth_bend_pass(ClothBendPass *) { abort(); }
void cloth_link_pass(ClothLinkPass *) { abort(); }
void cloth_bend_link_pass(ClothBendLinkPass *) { abort(); }
void cloth_tether_81c88940(const ClothTetherCall *, ClothTetherResult *) { abort(); }
int cloth_anchor_81c7bd00(const ClothAnchorCall *, ClothAnchorResult *) { abort(); }
uint32_t cloth_aabb_81b38800(const ClothAabbArgs *, ClothAabbResult *) { abort(); }
void cloth_cull_81b5a3c0(const ClothCullArgs *, ClothCullResult *) { abort(); }
uint32_t cloth_verlet_81c66a60(const ClothVerletArgs *) { abort(); }
uint32_t cloth_matrices_81cdff40(const ClothMatricesArgs *) { abort(); }
void cloth_capsule_batches(ClothCapBatches *) { abort(); }
void cloth_capsule_singles(ClothCapSingles *) { abort(); }
void cloth_sphere_records(const ClothSphereArgs *, ClothSphereResult *) { abort(); }
uint32_t cloth_skin_81db9a40(const ClothSkinParams *, const ClothSkinBlock *, ClothSkinLast *) { abort(); }
uint32_t cloth_bones_81ce6500(const ClothBonesArgs *) { abort(); }
}
