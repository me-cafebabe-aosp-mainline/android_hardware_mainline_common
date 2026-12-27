/*
 * SPDX-FileCopyrightText: The LineageOS Project
 * SPDX-License-Identifier: Apache-2.0
 */

#pragma once

#include <linux/videodev2.h>

#include <array>
#include <optional>
#include <utility>

#include <system/camera_metadata.h>

#include "v4l2/Controls.h"

namespace aidl::android::hardware::camera::mainline {

// ANDROID_CONTROL_AWB_MODE and EFFECT_MODE with their V4L2 values.
inline constexpr std::array<std::pair<uint8_t, int32_t>, 7> kAwbModes = {{
        {ANDROID_CONTROL_AWB_MODE_AUTO, V4L2_WHITE_BALANCE_AUTO},
        {ANDROID_CONTROL_AWB_MODE_INCANDESCENT, V4L2_WHITE_BALANCE_INCANDESCENT},
        {ANDROID_CONTROL_AWB_MODE_FLUORESCENT, V4L2_WHITE_BALANCE_FLUORESCENT},
        {ANDROID_CONTROL_AWB_MODE_WARM_FLUORESCENT, V4L2_WHITE_BALANCE_FLUORESCENT_H},
        {ANDROID_CONTROL_AWB_MODE_DAYLIGHT, V4L2_WHITE_BALANCE_DAYLIGHT},
        {ANDROID_CONTROL_AWB_MODE_CLOUDY_DAYLIGHT, V4L2_WHITE_BALANCE_CLOUDY},
        {ANDROID_CONTROL_AWB_MODE_SHADE, V4L2_WHITE_BALANCE_SHADE},
}};
inline constexpr std::array<std::pair<uint8_t, int32_t>, 6> kEffectModes = {{
        {ANDROID_CONTROL_EFFECT_MODE_OFF, V4L2_COLORFX_NONE},
        {ANDROID_CONTROL_EFFECT_MODE_MONO, V4L2_COLORFX_BW},
        {ANDROID_CONTROL_EFFECT_MODE_SEPIA, V4L2_COLORFX_SEPIA},
        {ANDROID_CONTROL_EFFECT_MODE_NEGATIVE, V4L2_COLORFX_NEGATIVE},
        {ANDROID_CONTROL_EFFECT_MODE_SOLARIZE, V4L2_COLORFX_SOLARIZATION},
        {ANDROID_CONTROL_EFFECT_MODE_AQUA, V4L2_COLORFX_AQUA},
}};

// Maps the few 3A controls Android asks for onto the V4L2 camera controls a
// device happens to have. Everything is best effort: a device without a
// control keeps doing whatever it does.
class DeviceControls {
  public:
    // `device` is the video node, or the sensor of a media controller
    // pipeline.
    explicit DeviceControls(ControlDevice* device);

    // Defaults when a session starts: automatic power line frequency
    // (antibanding), 3A unlocked.
    void Reset();

    // Constant frame rate (fixed AE fps range): do not let auto exposure
    // lower the frame rate in low light.
    void SetConstantFrameRate(bool constant);
    void SetAeLock(bool lock);
    void SetAwbLock(bool lock);
    // In steps of the camera's compensation step.
    void SetExposureCompensation(int32_t steps);
    // ANDROID_CONTROL_AWB_MODE and EFFECT_MODE.
    void SetAwbMode(uint8_t mode);
    void SetEffectMode(uint8_t mode);
    // Auto exposure with a fixed ISO the device has, or with its own choice
    // for nullopt.
    void SetSensitivity(std::optional<int32_t> iso);

  private:
    ControlDevice* const device_;
    const ImageControls image_;
    std::optional<int32_t> compensation_;
    std::optional<uint8_t> awb_mode_;
    std::optional<uint8_t> effect_mode_;
    // The menu index last set, -1 for automatic.
    std::optional<int32_t> sensitivity_;
    std::optional<bool> constant_frame_rate_;
    bool ae_locked_ = false;
    bool awb_locked_ = false;
    // Auto exposure mode to go back to after an AE lock without
    // V4L2_CID_3A_LOCK.
    std::optional<int32_t> auto_exposure_mode_;
};

}  // namespace aidl::android::hardware::camera::mainline
