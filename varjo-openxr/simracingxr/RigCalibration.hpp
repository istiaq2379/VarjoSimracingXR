#pragma once

#include "HandGestures.hpp"
#include "RigConfig.hpp"

// Keyboard driven calibration: select a mask primitive, nudge its position, rotation and
// size until it covers the real seat / wheel / button box, then persist it to disk.
// Hand gestures provide the same edits by direct manipulation: pinch near a primitive to
// grab and move it, pinch with both hands to resize it, make a fist to cancel a drag.
// Keys 1, 2 and 3 switch the cabin, wheel and button box masks, whatever is selected.
class RigCalibration
{
public:
    explicit RigCalibration(const std::string& configPath);

    // Returns true if the key was consumed by calibration.
    bool handleKey(char key);

    void updateGestures(const GestureState& gestures);

    const RigConfig& config() const { return m_config; }
    bool configDirty() const { return m_configDirty; }
    void clearConfigDirty() { m_configDirty = false; }

    RigState makeState(float steeringAngleRadians) const;

    void printHelp() const;

private:
    enum class EditMode { Translate, Rotate, Size };

    MaskPrimitive* selected();
    void printSelection() const;
    void toggleMaskGroup(int index);
    void printMaskStates() const;
    int findPrimitiveNear(const XrVector3f& point) const;

    RigConfig m_config;
    std::string m_configPath;
    int m_selected = 0;
    EditMode m_mode = EditMode::Translate;
    int m_axis = 0;  // 0 = X, 1 = Y, 2 = Z
    float m_step = 0.01f;
    bool m_maskMode = false;
    bool m_virtualEnvironment = false;
    bool m_configDirty = true;

    bool m_gestureEnabled = true;
    int m_dragPrimitive = -1;
    XrVector3f m_dragStartPinch{0.0f, 0.0f, 0.0f};
    XrVector3f m_dragStartCenter{0.0f, 0.0f, 0.0f};
    XrVector3f m_dragStartSize{0.0f, 0.0f, 0.0f};
    float m_dragStartHandSpan = 0.0f;
};
