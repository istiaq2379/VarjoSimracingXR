#include "RigConfig.hpp"

#include <fstream>
#include <sstream>

namespace
{
const char* shapeToString(MaskShape shape)
{
    switch (shape) {
        case MaskShape::Cylinder: return "cylinder";
        case MaskShape::Torus: return "torus";
        case MaskShape::Box:
        default: return "box";
    }
}

MaskShape shapeFromString(const std::string& s)
{
    if (s == "cylinder") return MaskShape::Cylinder;
    if (s == "torus") return MaskShape::Torus;
    return MaskShape::Box;
}
}  // namespace

RigConfig RigConfig::makeDefault()
{
    RigConfig config;

    // Seat and body: the volume the driver occupies, so torso, arms and legs stay real.
    MaskPrimitive seat;
    seat.name = "seat";
    seat.shape = MaskShape::Box;
    seat.center = {0.0f, -0.55f, 0.15f};
    seat.size = {0.35f, 0.55f, 0.45f};
    config.primitives.push_back(seat);

    // Wheel rim: rotationally symmetric, so it never needs the steering angle.
    MaskPrimitive rim;
    rim.name = "wheel_rim";
    rim.shape = MaskShape::Torus;
    rim.center = config.hubCenter;
    rim.eulerRadians = {-0.35f, 0.0f, 0.0f};
    rim.size = {0.15f, 0.022f, 0.0f};
    config.primitives.push_back(rim);

    // Wheel hub and spokes: asymmetric, follows telemetry.
    MaskPrimitive hub;
    hub.name = "wheel_hub";
    hub.shape = MaskShape::Cylinder;
    hub.center = config.hubCenter;
    hub.eulerRadians = {-0.35f + 1.5707963f, 0.0f, 0.0f};
    hub.size = {0.075f, 0.025f, 0.0f};
    hub.rotatesWithSteering = true;
    config.primitives.push_back(hub);

    // Button box mounted on the rig, not the wheel, so it stays static.
    MaskPrimitive box;
    box.name = "button_box";
    box.shape = MaskShape::Box;
    box.center = {0.28f, -0.12f, -0.5f};
    box.eulerRadians = {-0.35f, 0.0f, 0.0f};
    box.size = {0.09f, 0.03f, 0.06f};
    config.primitives.push_back(box);

    return config;
}

bool RigConfig::save(const std::string& path) const
{
    std::ofstream out(path);
    if (!out) return false;

    out << "rigPose " << rigPose.position.x << ' ' << rigPose.position.y << ' ' << rigPose.position.z << ' ' << rigPose.orientation.x << ' '
        << rigPose.orientation.y << ' ' << rigPose.orientation.z << ' ' << rigPose.orientation.w << '\n';
    out << "hubAxis " << hubAxis.x << ' ' << hubAxis.y << ' ' << hubAxis.z << '\n';
    out << "hubCenter " << hubCenter.x << ' ' << hubCenter.y << ' ' << hubCenter.z << '\n';
    out << "wheelLockDegrees " << wheelLockDegrees << '\n';
    out << "steeringSign " << steeringSign << '\n';
    out << "dilation " << dilation << '\n';

    for (const MaskPrimitive& p : primitives) {
        out << "primitive " << p.name << ' ' << shapeToString(p.shape) << ' ' << p.center.x << ' ' << p.center.y << ' ' << p.center.z << ' '
            << p.eulerRadians.x << ' ' << p.eulerRadians.y << ' ' << p.eulerRadians.z << ' ' << p.size.x << ' ' << p.size.y << ' ' << p.size.z << ' '
            << (p.rotatesWithSteering ? 1 : 0) << ' ' << (p.enabled ? 1 : 0) << '\n';
    }
    return true;
}

bool RigConfig::load(const std::string& path)
{
    std::ifstream in(path);
    if (!in) return false;

    RigConfig loaded;
    loaded.primitives.clear();

    std::string line;
    while (std::getline(in, line)) {
        std::istringstream ss(line);
        std::string key;
        ss >> key;
        if (key == "rigPose") {
            ss >> loaded.rigPose.position.x >> loaded.rigPose.position.y >> loaded.rigPose.position.z >> loaded.rigPose.orientation.x >>
                loaded.rigPose.orientation.y >> loaded.rigPose.orientation.z >> loaded.rigPose.orientation.w;
        } else if (key == "hubAxis") {
            ss >> loaded.hubAxis.x >> loaded.hubAxis.y >> loaded.hubAxis.z;
        } else if (key == "hubCenter") {
            ss >> loaded.hubCenter.x >> loaded.hubCenter.y >> loaded.hubCenter.z;
        } else if (key == "wheelLockDegrees") {
            ss >> loaded.wheelLockDegrees;
        } else if (key == "steeringSign") {
            ss >> loaded.steeringSign;
        } else if (key == "dilation") {
            ss >> loaded.dilation;
        } else if (key == "primitive") {
            MaskPrimitive p;
            std::string shape;
            int rotates = 0;
            int enabled = 1;
            ss >> p.name >> shape >> p.center.x >> p.center.y >> p.center.z >> p.eulerRadians.x >> p.eulerRadians.y >> p.eulerRadians.z >> p.size.x >>
                p.size.y >> p.size.z >> rotates >> enabled;
            p.shape = shapeFromString(shape);
            p.rotatesWithSteering = rotates != 0;
            p.enabled = enabled != 0;
            loaded.primitives.push_back(p);
        }
    }

    if (loaded.primitives.empty()) return false;
    *this = loaded;
    return true;
}
