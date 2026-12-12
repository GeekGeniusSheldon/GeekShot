// A 3D image gets the 2D-array-compatible flag, and the 2D-view-compatible one only when VK_EXT_image_2d_view_of_3d is on
// (vk_texture.cpp's image creation, cut): the flags it had before are kept, and 2D images get nothing.
#include "check.h"

#include <cstdint>
#include <initializer_list>

enum { VK_IMAGE_TYPE_2D = 1, VK_IMAGE_TYPE_3D = 2, VK_IMAGE_CREATE_2D_ARRAY_COMPATIBLE_BIT = 32,
       VK_IMAGE_CREATE_2D_VIEW_COMPATIBLE_BIT_EXT = 128 };
static struct { bool view_2d_of_3d; } dev;

static unsigned run(int type, bool enabled, unsigned prior) {
    struct { int type; } x{type};
    dev.view_2d_of_3d = enabled;
    unsigned flags = prior;
#include "cut/tex_3d_view_flags.inc"
    return flags;
}

TEST_CASE("3D images carry the 2D-view flag only with the extension, keeping their other flags") {
    for (unsigned prior : {0u, 1u, 2u, 4u, 7u})
        for (bool enabled : {false, true}) {
            CAPTURE(prior);
            CAPTURE(enabled);
            CHECK(run(VK_IMAGE_TYPE_2D, enabled, prior) == prior);
            CHECK(run(VK_IMAGE_TYPE_3D, enabled, prior) ==
                  (prior | VK_IMAGE_CREATE_2D_ARRAY_COMPATIBLE_BIT | (enabled ? VK_IMAGE_CREATE_2D_VIEW_COMPATIBLE_BIT_EXT : 0)));
        }
}
