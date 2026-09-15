#pragma once

#include <openxr/openxr.h>

#include <string>
#include <vector>

// Procedural description of the physical sim racing rig. All dimensions in meters.
// Nothing here comes from a mesh asset - the whole cockpit cutout is a handful of
// primitives so it can be retuned live from inside the headset.

enum class MaskShape {
    Box,
    Cylinder,  // axis along local Y
    Torus,     // ring in local XY plane, axis along local Z
};

struct MaskPrimitive {
    std::string name;
    MaskShape shape = MaskShape::Box;

    XrVector3f center{0.0f, 0.0f, 0.0f};
    XrVector3f eulerRadians{0.0f, 0.0f, 0.0f};  // pitch(X), yaw(Y), roll(Z)

    // Box: half extents. Cylinder: x = radius, y = half height. Torus: x = ring radius, y = tube radius.
    XrVector3f size{0.1f, 0.1f, 0.1f};

    // Hub and spokes follow the steering angle; a rim torus is symmetric and must not.
    bool rotatesWithSteering = false;

    bool enabled = true;
};

struct RigConfig {
    // Rig origin relative to the calibration reference space (seated origin, later a spatial anchor).
    XrPosef rigPose{{0.0f, 0.0f, 0.0f, 1.0f}, {0.0f, 0.0f, 0.0f}};

    std::vector<MaskPrimitive> primitives;

    // Steering axis in rig-local space and the point the wheel rotates about.
    XrVector3f hubAxis{0.0f, 0.0f, 1.0f};
    XrVector3f hubCenter{0.0f, -0.15f, -0.55f};

    float wheelLockDegrees = 900.0f;
    float steeringSign = 1.0f;

    // Silhouette inflation along vertex normals, hides small registration error.
    float dilation = 0.005f;

    static RigConfig makeDefault();

    bool save(const std::string& path) const;
    bool load(const std::string& path);
};

// Per-frame state handed to the renderer.
struct RigState {
    XrPosef rigPose{{0.0f, 0.0f, 0.0f, 1.0f}, {0.0f, 0.0f, 0.0f}};
    float steeringAngleRadians = 0.0f;
    bool visible = true;
    // False draws solid shaded geometry for calibration; true draws an alpha-0 passthrough cutout.
    bool maskMode = false;
    // Opaque background. Without it the whole view is already passthrough and the cutout is invisible.
    bool virtualEnvironment = true;
    XrVector3f environmentColor{0.05f, 0.06f, 0.09f};
    // Index into RigConfig::primitives currently being edited, or -1.
    int selectedPrimitive = -1;
};
