#include "RigCalibration.hpp"

#include <cmath>
#include <cstdio>

namespace
{
float& axisRef(XrVector3f& v, int axis) { return axis == 0 ? v.x : (axis == 1 ? v.y : v.z); }

const char* axisName(int axis) { return axis == 0 ? "X" : (axis == 1 ? "Y" : "Z"); }

float distanceSquared(const XrVector3f& a, const XrVector3f& b)
{
    const float dx = a.x - b.x;
    const float dy = a.y - b.y;
    const float dz = a.z - b.z;
    return dx * dx + dy * dy + dz * dz;
}

// Largest dimension of a primitive, used as the grab radius.
float primitiveReach(const MaskPrimitive& p)
{
    switch (p.shape) {
        case MaskShape::Torus: return p.size.x + p.size.y;
        case MaskShape::Cylinder: return (std::max)(p.size.x, p.size.y);
        case MaskShape::Box:
        default: return (std::max)(p.size.x, (std::max)(p.size.y, p.size.z));
    }
}

// The masks switched together by one key, matched by primitive name.
struct MaskGroup
{
    const char* label;
    const char* members[2];
};

const MaskGroup kMaskGroups[] = {
    {"cabin", {"seat", nullptr}},
    {"wheel", {"wheel_rim", "wheel_hub"}},
    {"button box", {"button_box", nullptr}},
};

bool inGroup(const MaskPrimitive& p, const MaskGroup& group)
{
    for (const char* member : group.members) {
        if (member && p.name == member) return true;
    }
    return false;
}

enum class GroupState { Missing, Off, On };

// On when any member is enabled.
GroupState groupState(const RigConfig& config, const MaskGroup& group)
{
    GroupState state = GroupState::Missing;
    for (const MaskPrimitive& p : config.primitives) {
        if (!inGroup(p, group)) continue;
        if (p.enabled) return GroupState::On;
        state = GroupState::Off;
    }
    return state;
}

const char* groupStateName(GroupState state) { return state == GroupState::On ? "ON" : (state == GroupState::Off ? "OFF" : "none"); }
}  // namespace

RigCalibration::RigCalibration(const std::string& configPath)
    : m_configPath(configPath)
{
    if (m_config.load(configPath)) {
        printf("Loaded rig calibration from %s\n", configPath.c_str());
    } else {
        m_config = RigConfig::makeDefault();
        printf("No rig calibration at %s, starting from defaults\n", configPath.c_str());
    }
}

MaskPrimitive* RigCalibration::selected()
{
    if (m_selected < 0 || m_selected >= static_cast<int>(m_config.primitives.size())) return nullptr;
    return &m_config.primitives[m_selected];
}

void RigCalibration::printSelection() const
{
    if (m_selected < 0 || m_selected >= static_cast<int>(m_config.primitives.size())) return;
    const MaskPrimitive& p = m_config.primitives[m_selected];
    const char* mode = m_mode == EditMode::Translate ? "translate" : (m_mode == EditMode::Rotate ? "rotate" : "size");
    printf("[%d] %-12s %-9s axis %s step %.3f  center(%.3f %.3f %.3f) size(%.3f %.3f %.3f)%s\n", m_selected, p.name.c_str(), mode, axisName(m_axis), m_step,
        p.center.x, p.center.y, p.center.z, p.size.x, p.size.y, p.size.z, p.enabled ? "" : "  [disabled]");
}

void RigCalibration::printMaskStates() const
{
    printf("Masks: cabin %s, wheel %s, button box %s\n", groupStateName(groupState(m_config, kMaskGroups[0])),
        groupStateName(groupState(m_config, kMaskGroups[1])), groupStateName(groupState(m_config, kMaskGroups[2])));
}

void RigCalibration::toggleMaskGroup(int index)
{
    const MaskGroup& group = kMaskGroups[index];
    const GroupState state = groupState(m_config, group);
    if (state == GroupState::Missing) {
        printf("This calibration has no %s mask\n", group.label);
        return;
    }

    const bool enable = state == GroupState::Off;
    for (size_t i = 0; i < m_config.primitives.size(); i++) {
        MaskPrimitive& p = m_config.primitives[i];
        if (!inGroup(p, group)) continue;
        p.enabled = enable;
        // A hidden mask must not keep following the hand.
        if (!enable && m_dragPrimitive == static_cast<int>(i)) {
            m_dragPrimitive = -1;
            m_dragStartHandSpan = 0.0f;
        }
    }
    m_configDirty = true;  // the renderer draws from its own copy
    printMaskStates();
}

bool RigCalibration::handleKey(char key)
{
    MaskPrimitive* p = selected();

    switch (key) {
        case '\t':
            if (!m_config.primitives.empty()) {
                m_selected = (m_selected + 1) % static_cast<int>(m_config.primitives.size());
                printSelection();
            }
            return true;
        case 'g': m_mode = EditMode::Translate; printSelection(); return true;
        case 'r': m_mode = EditMode::Rotate; printSelection(); return true;
        case 's': m_mode = EditMode::Size; printSelection(); return true;
        case 'x': m_axis = 0; printSelection(); return true;
        case 'y': m_axis = 1; printSelection(); return true;
        case 'z': m_axis = 2; printSelection(); return true;
        case '[': m_step = (std::max)(0.001f, m_step * 0.5f); printSelection(); return true;
        case ']': m_step = (std::min)(0.1f, m_step * 2.0f); printSelection(); return true;
        case 'm':
            m_maskMode = !m_maskMode;
            // Calibration needs to see the real rig, so the void follows mask mode by default.
            m_virtualEnvironment = m_maskMode;
            printf("Mask mode: %s\n", m_maskMode ? "ON (passthrough cutout)" : "OFF (solid calibration shapes)");
            printMaskStates();
            return true;
        case 'v':
            m_virtualEnvironment = !m_virtualEnvironment;
            printf("Virtual environment: %s\n", m_virtualEnvironment ? "ON (opaque void)" : "OFF (full passthrough)");
            return true;
        case 'j':
            m_gestureEnabled = !m_gestureEnabled;
            m_dragPrimitive = -1;
            printf("Hand gesture editing: %s\n", m_gestureEnabled ? "ON" : "OFF");
            return true;
        case '1': toggleMaskGroup(0); return true;
        case '2': toggleMaskGroup(1); return true;
        case '3': toggleMaskGroup(2); return true;
        case 'h': printHelp(); return true;
        case 'w':
            if (m_config.save(m_configPath)) {
                printf("Saved rig calibration to %s\n", m_configPath.c_str());
            } else {
                printf("FAILED to save rig calibration to %s\n", m_configPath.c_str());
            }
            return true;
        default: break;
    }

    if (!p) return false;

    switch (key) {
        case 'n':
            p->enabled = !p->enabled;
            m_configDirty = true;
            if (!p->enabled && m_dragPrimitive == m_selected) m_dragPrimitive = -1;  // a hidden mask must not follow the hand
            printSelection();
            return true;
        case 'k':
            p->rotatesWithSteering = !p->rotatesWithSteering;
            m_configDirty = true;
            printf("[%d] %s rotatesWithSteering: %s\n", m_selected, p->name.c_str(), p->rotatesWithSteering ? "yes" : "no");
            return true;
        case '+':
        case '=':
        case '-':
        case '_': {
            const float sign = (key == '+' || key == '=') ? 1.0f : -1.0f;
            switch (m_mode) {
                case EditMode::Translate: axisRef(p->center, m_axis) += sign * m_step; break;
                case EditMode::Rotate: axisRef(p->eulerRadians, m_axis) += sign * m_step * 2.0f; break;
                case EditMode::Size: axisRef(p->size, m_axis) = (std::max)(0.001f, axisRef(p->size, m_axis) + sign * m_step); break;
            }
            m_configDirty = true;
            printSelection();
            return true;
        }
        default: return false;
    }
}

int RigCalibration::findPrimitiveNear(const XrVector3f& point) const
{
    int best = -1;
    float bestDistance = 0.0f;
    for (size_t i = 0; i < m_config.primitives.size(); i++) {
        const MaskPrimitive& p = m_config.primitives[i];
        if (!p.enabled) continue;

        const float grabRadius = primitiveReach(p) + 0.08f;
        const float d = distanceSquared(point, p.center);
        if (d > grabRadius * grabRadius) continue;
        if (best < 0 || d < bestDistance) {
            best = static_cast<int>(i);
            bestDistance = d;
        }
    }
    return best;
}

void RigCalibration::updateGestures(const GestureState& gestures)
{
    if (!m_gestureEnabled) return;

    // A fist abandons the current drag and restores the primitive.
    for (const HandGesture& hand : gestures.hands) {
        if (hand.fistStarted && m_dragPrimitive >= 0) {
            MaskPrimitive& p = m_config.primitives[m_dragPrimitive];
            p.center = m_dragStartCenter;
            p.size = m_dragStartSize;
            m_dragPrimitive = -1;
            m_configDirty = true;
            printf("Drag cancelled\n");
            return;
        }
    }

    const HandGesture& primary = gestures.right().pinching ? gestures.right() : gestures.left();

    if (m_dragPrimitive < 0) {
        if (!primary.pinchStarted) return;

        const int hit = findPrimitiveNear(primary.pinchPose.position);
        if (hit < 0) return;

        m_dragPrimitive = hit;
        m_selected = hit;
        m_dragStartPinch = primary.pinchPose.position;
        m_dragStartCenter = m_config.primitives[hit].center;
        m_dragStartSize = m_config.primitives[hit].size;
        m_dragStartHandSpan = 0.0f;
        printf("Grabbed [%d] %s\n", hit, m_config.primitives[hit].name.c_str());
        return;
    }

    MaskPrimitive& p = m_config.primitives[m_dragPrimitive];

    if (gestures.bothPinching()) {
        const float span = std::sqrt(distanceSquared(gestures.left().pinchPose.position, gestures.right().pinchPose.position));
        if (m_dragStartHandSpan <= 0.0f) {
            m_dragStartHandSpan = span;
        } else if (m_dragStartHandSpan > 0.01f) {
            const float scale = (std::max)(0.1f, span / m_dragStartHandSpan);
            p.size = {(std::max)(0.001f, m_dragStartSize.x * scale), (std::max)(0.001f, m_dragStartSize.y * scale),
                (std::max)(0.001f, m_dragStartSize.z * scale)};
            m_configDirty = true;
        }
        return;
    }

    m_dragStartHandSpan = 0.0f;

    if (primary.pinching) {
        p.center = {m_dragStartCenter.x + (primary.pinchPose.position.x - m_dragStartPinch.x),
            m_dragStartCenter.y + (primary.pinchPose.position.y - m_dragStartPinch.y),
            m_dragStartCenter.z + (primary.pinchPose.position.z - m_dragStartPinch.z)};
        m_configDirty = true;
        return;
    }

    m_dragPrimitive = -1;
    printSelection();
}

RigState RigCalibration::makeState(float steeringAngleRadians) const
{
    RigState state;
    state.steeringAngleRadians = steeringAngleRadians;
    state.maskMode = m_maskMode;
    state.virtualEnvironment = m_virtualEnvironment;
    state.visible = true;
    state.selectedPrimitive = m_maskMode ? -1 : m_selected;
    return state;
}

void RigCalibration::printHelp() const
{
    printf(
        "\nRig calibration controls (type them in this console or in the mirror window):\n"
        "  c      recentre: put the rig at your current seated head position (look straight ahead)\n"
        "  TAB    select next primitive\n"
        "  g/r/s  choose what + and - change: translate / rotate / size\n"
        "  x/y/z  choose axis\n"
        "  +/-    move, turn or resize the selected primitive by one step\n"
        "  [/]    halve / double the step size\n"
        "  n      enable or disable the selected primitive\n"
        "  1/2/3  switch the cabin / wheel / button box mask on or off\n"
        "  k      toggle whether it follows the steering angle\n"
        "  m      toggle mask mode (passthrough cutout) vs solid shapes\n"
        "  v      toggle virtual environment (opaque void) on/off\n"
        "  j      toggle hand gesture editing\n"
        "  w      write calibration to disk\n"
        "  h      this help\n"
        "  ESC    quit\n"
        "\nHand gestures (needs --use-hands):\n"
        "  pinch near a shape   grab and move it\n"
        "  pinch with both hands resize the grabbed shape\n"
        "  make a fist          cancel the current drag\n\n");
}
