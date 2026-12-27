/*
 * SPDX-FileCopyrightText: The LineageOS Project
 * SPDX-License-Identifier: Apache-2.0
 */

#pragma once

#include <cstdint>
#include <map>
#include <optional>
#include <utility>
#include <vector>

namespace aidl::android::hardware::camera::mainline {

// The range of an integer control.
struct ControlRange {
    int32_t minimum = 0;
    int32_t maximum = 0;
    int32_t step = 1;
    int32_t default_value = 0;
};

// An entry of a menu control; `value` is only set for integer menus.
struct ControlMenuItem {
    int32_t index = 0;
    int64_t value = 0;
};

// Integer V4L2 controls, as offered by video nodes and sub-devices alike.
class ControlDevice {
  public:
    virtual ~ControlDevice() = default;

    // GetControl() returns nullopt when the control does not exist or can not
    // be read.
    virtual bool HasControl(uint32_t id) = 0;
    virtual std::optional<int32_t> GetControl(uint32_t id) = 0;
    virtual bool SetControl(uint32_t id, int32_t value) = 0;
    // The current range of a control (some change, e.g. a sensor's exposure
    // with its vertical blanking); nullopt when it does not exist.
    virtual std::optional<ControlRange> GetControlRange(uint32_t /*id*/) { return std::nullopt; }
    // The entries of a menu control, empty when it does not exist.
    virtual std::vector<ControlMenuItem> GetControlMenu(uint32_t /*id*/) { return {}; }
};

// Several devices as one, e.g. the stages of a capture pipeline: a control
// goes to the first that has it. The devices must outlive this.
class ChainedControls : public ControlDevice {
  public:
    void Add(ControlDevice* device) { devices_.push_back(device); }

    bool HasControl(uint32_t id) override { return Owner(id) != nullptr; }
    std::optional<int32_t> GetControl(uint32_t id) override;
    bool SetControl(uint32_t id, int32_t value) override;
    std::optional<ControlRange> GetControlRange(uint32_t id) override;
    std::vector<ControlMenuItem> GetControlMenu(uint32_t id) override;

  private:
    ControlDevice* Owner(uint32_t id);

    std::vector<ControlDevice*> devices_;
};

// Picture adjustments a device's controls offer.
struct ImageControls {
    // V4L2_CID_AUTO_EXPOSURE_BIAS: one compensation step in thousandths of an
    // EV (0 without it), and the menu index of each number of steps.
    int32_t exposure_step = 0;
    std::map<int32_t, int32_t> exposure_bias;
    // Values of V4L2_CID_AUTO_N_PRESET_WHITE_BALANCE and V4L2_CID_COLORFX.
    std::vector<int32_t> white_balance_presets;
    std::vector<int32_t> color_effects;
    // V4L2_CID_ISO_SENSITIVITY: the menu index of each ISO, empty without the
    // auto / manual switch next to it.
    std::map<int32_t, int32_t> sensitivities;
};

ImageControls ProbeImageControls(ControlDevice& device);

// Triggered autofocus, as far as a device's controls allow it.
struct FocusControls {
    // V4L2_CID_AUTO_FOCUS_START, _STOP and _STATUS.
    bool autofocus = false;
    // V4L2_CID_FOCUS_AUTO next to them: continuous autofocus.
    bool continuous = false;
};

FocusControls ProbeFocusControls(ControlDevice& device);

// ioctl() retrying on EINTR.
int Xioctl(int fd, unsigned request, void* arg);

// The ControlDevice operations on a V4L2 file descriptor. `name` is for the
// log.
bool HasV4l2Control(int fd, uint32_t id);
std::optional<int32_t> GetV4l2Control(int fd, uint32_t id);
std::optional<ControlRange> GetV4l2ControlRange(int fd, uint32_t id);
std::vector<ControlMenuItem> GetV4l2ControlMenu(int fd, uint32_t id);
bool SetV4l2Control(int fd, const char* name, uint32_t id, int32_t value);

}  // namespace aidl::android::hardware::camera::mainline
