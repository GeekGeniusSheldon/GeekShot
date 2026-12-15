// (longshot) The headset's controllers (docs/dev/reference/headset.md#the-controllers): OpenXR's actions on the headset's own
// session (vk_headset.cpp), read on its thread each frame and handed to the game side as one more controller
// (mkwvk_headset_pad, host/headset_pad.c). With the Headset row off none of this is called.
#pragma once

#include <vector>

#define XR_NO_PROTOTYPES
#include "../../third_party/openxr/include/openxr/openxr.h"

namespace mkwvk::headset::controls {

/// Before the instance is made: the controllers' extensions the runtime lists, added to names
void instance_extensions(PFN_xrGetInstanceProcAddr proc, std::vector<const char*>& names);
/// The instance refused the controllers' extensions: their profiles are not offered
void no_extensions();
/// The session is made: the actions, each profile's bindings and the aim spaces, attached to it. Failing, the headset goes on
/// without its controllers (one line says why)
void make(PFN_xrGetInstanceProcAddr proc, XrInstance instance, XrSession session);
/// Each frame the headset's thread ends: the actions read and the aims located at time in room, and the vibration played
void frame(XrSpace room, XrTime time);
/// The runtime moved the room's space (a recenter), from this frame on: the aims jump
void recentred();
/// The runtime bound another controller (XR_TYPE_EVENT_DATA_INTERACTION_PROFILE_CHANGED): said in the log
void profile_changed();
/// The session stops or is over: no controllers until a frame reads them again
void stopped();

}  // namespace mkwvk::headset::controls
