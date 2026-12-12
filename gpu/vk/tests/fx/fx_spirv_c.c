/* gpu/vk/fx_spirv.h built as C (the renderer's effect template check): what it says of a module, as one line, for
   fx_template.cpp. */
#include <stdio.h>
#include <string.h>
#include "gpu/vk/fx_spirv.h"
void fx_c_say(const uint32_t *words, size_t n, char *out, size_t cap) {
    FxShaderInfo info;
    char why[300];
    if (!fx_spirv_check(words, n, &info, why, sizeof why)) {
        snprintf(out, cap, "no %s", why);
        return;
    }
    size_t at = (size_t)snprintf(out, cap, "ok params %d push %u loops %d cost %u uv %d scene %d", info.nparams,
                                 info.push_bytes, info.loops, info.loop_cost, info.has_uv, info.samples_scene);
    for (int k = 0; k < info.nparams && at < cap; k++)
        at += (size_t)snprintf(out + at, cap - at, " %s@%u/%u", info.params[k].name, info.params[k].offset,
                               info.params[k].components);
    static char src[1 << 20];
    const long len = fx_spirv_source(words, n, src, sizeof src);
    if (at < cap) snprintf(out + at, cap - at, " source %ld", len);
}
