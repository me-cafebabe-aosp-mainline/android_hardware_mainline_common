/*
 * SPDX-FileCopyrightText: The LineageOS Project
 * SPDX-License-Identifier: Apache-2.0
 */

#pragma once

#include <cstdint>
#include <optional>

#include <system/camera_metadata.h>

#include "v4l2/Controls.h"

namespace aidl::android::hardware::camera::mainline {

// Runs ANDROID_CONTROL_AF_MODE / AF_TRIGGER on a sensor's autofocus controls
// and keeps ANDROID_CONTROL_AF_STATE. Does nothing for a fixed focus device.
// The device has to be streaming.
class FocusControl {
  public:
    FocusControl(ControlDevice* device, const FocusControls& controls);

    // Forgets the mode, so that the next Apply() programs it again.
    void Reset();

    // The AF settings of a request.
    void Apply(uint8_t mode, uint8_t trigger);

    // Polls a running scan; call once per captured frame.
    void Update();

    uint8_t state() const { return state_; }
    bool moving() const { return state_ == ANDROID_CONTROL_AF_STATE_ACTIVE_SCAN; }

  private:
    ControlDevice* const device_;
    const FocusControls controls_;
    std::optional<uint8_t> mode_;
    uint8_t state_ = ANDROID_CONTROL_AF_STATE_INACTIVE;
    int scan_frames_ = 0;
    bool scan_seen_busy_ = false;
};

}  // namespace aidl::android::hardware::camera::mainline
