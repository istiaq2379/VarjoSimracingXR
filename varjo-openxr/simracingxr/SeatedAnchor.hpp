#pragma once

#include <openxr/openxr.h>

// Seated anchor (SR-04): the rig primitives are laid out around the seated head (seat
// below it, wheel in front of it), so they are drawn relative to a head pose captured at
// recentre, not relative to the runtime's LOCAL origin, which can sit at floor level.
// Plain math only (no D3D, no Windows), so the API layer can reuse it.

// The anchor for a head pose: the head's position, turned only by the head's yaw (about +Y).
// Pitch and roll are dropped, so looking down or tilting the head while recentring does not
// tilt the rig. Looking straight up or down gives yaw 0.
XrPosef seatedAnchorFromHeadPose(const XrPosef& head);

// Yaw of an orientation in degrees, about +Y; 0 looks along -Z.
float yawDegrees(const XrQuaternionf& orientation);

// parent * child: child given in parent's frame, returned in parent's base frame.
XrPosef composePose(const XrPosef& parent, const XrPosef& child);

// The inverse pose: composePose(invertPose(p), p) is the identity.
XrPosef invertPose(const XrPosef& pose);
