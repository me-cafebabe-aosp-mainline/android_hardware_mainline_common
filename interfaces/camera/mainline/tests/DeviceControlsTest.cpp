/*
 * SPDX-FileCopyrightText: The LineageOS Project
 * SPDX-License-Identifier: Apache-2.0
 */

#include "session/DeviceControls.h"

#include <linux/videodev2.h>

#include <gtest/gtest.h>
#include <system/camera_metadata.h>

#include "tests/FakeVideoDevice.h"

namespace aidl::android::hardware::camera::mainline {
namespace {

std::vector<ControlMenuItem> Menu(const std::vector<int64_t>& values) {
    std::vector<ControlMenuItem> items;
    for (const int64_t value : values) items.push_back({static_cast<int32_t>(items.size()), value});
    return items;
}

ImageControls ProbeBias(const std::vector<int64_t>& values) {
    FakeVideoDevice device({}, {});
    device.menus()[V4L2_CID_AUTO_EXPOSURE_BIAS] = Menu(values);
    return ProbeImageControls(device);
}

TEST(ProbeImageControlsTest, NoControls) {
    FakeVideoDevice device({}, {});
    const ImageControls controls = ProbeImageControls(device);
    EXPECT_EQ(controls.exposure_step, 0);
    EXPECT_TRUE(controls.exposure_bias.empty());
    EXPECT_TRUE(controls.white_balance_presets.empty());
    EXPECT_TRUE(controls.color_effects.empty());
    EXPECT_TRUE(controls.sensitivities.empty());
}

TEST(ProbeImageControlsTest, ExposureBias) {
    const ImageControls half = ProbeBias({-2000, -1500, -1000, -500, 0, 500, 1000, 1500, 2000});
    EXPECT_EQ(half.exposure_step, 500);
    EXPECT_EQ(half.exposure_bias.size(), 9u);
    EXPECT_EQ(half.exposure_bias.at(-4), 0);
    EXPECT_EQ(half.exposure_bias.at(4), 8);

    // Steps of 1 EV, less than 2 EV, a gap, and no zero.
    for (const auto& values :
         std::vector<std::vector<int64_t>>{{-2000, -1000, 0, 1000, 2000},
                                           {-1000, -500, 0, 500, 1000},
                                           {-2000, -1500, -500, 0, 500, 1000, 1500, 2000},
                                           {-2000, -1500, -1000, -500, 500, 1000, 1500, 2000}}) {
        const ImageControls refused = ProbeBias(values);
        EXPECT_EQ(refused.exposure_step, 0);
        EXPECT_TRUE(refused.exposure_bias.empty());
    }
}

TEST(ProbeImageControlsTest, Sensitivity) {
    FakeVideoDevice device({}, {});
    device.menus()[V4L2_CID_ISO_SENSITIVITY] = Menu({100000, 200000, 400000});
    EXPECT_TRUE(ProbeImageControls(device).sensitivities.empty());

    device.controls()[V4L2_CID_ISO_SENSITIVITY_AUTO] = V4L2_ISO_SENSITIVITY_AUTO;
    const std::map<int32_t, int32_t> isos = {{100, 0}, {200, 1}, {400, 2}};
    EXPECT_EQ(ProbeImageControls(device).sensitivities, isos);
    device.menus()[V4L2_CID_ISO_SENSITIVITY] = Menu({100, 200, 400});
    EXPECT_EQ(ProbeImageControls(device).sensitivities, isos);
}

TEST(DeviceControlsTest, PictureControls) {
    FakeVideoDevice device({}, {});
    device.menus()[V4L2_CID_AUTO_EXPOSURE_BIAS] =
            Menu({-2000, -1500, -1000, -500, 0, 500, 1000, 1500, 2000});
    device.menus()[V4L2_CID_AUTO_N_PRESET_WHITE_BALANCE] = {{V4L2_WHITE_BALANCE_AUTO, 0},
                                                            {V4L2_WHITE_BALANCE_DAYLIGHT, 0}};
    device.menus()[V4L2_CID_COLORFX] = {{V4L2_COLORFX_NONE, 0}, {V4L2_COLORFX_SEPIA, 0}};
    device.menus()[V4L2_CID_ISO_SENSITIVITY] = Menu({100, 200, 400});
    for (const uint32_t id :
         {V4L2_CID_AUTO_EXPOSURE_BIAS, V4L2_CID_AUTO_N_PRESET_WHITE_BALANCE, V4L2_CID_COLORFX,
          V4L2_CID_ISO_SENSITIVITY, V4L2_CID_ISO_SENSITIVITY_AUTO}) {
        device.controls()[id] = -1;
    }
    auto& values = device.controls();

    DeviceControls controls(&device);
    controls.SetExposureCompensation(2);
    EXPECT_EQ(values[V4L2_CID_AUTO_EXPOSURE_BIAS], 6);
    controls.SetAwbMode(ANDROID_CONTROL_AWB_MODE_DAYLIGHT);
    EXPECT_EQ(values[V4L2_CID_AUTO_N_PRESET_WHITE_BALANCE], V4L2_WHITE_BALANCE_DAYLIGHT);
    controls.SetEffectMode(ANDROID_CONTROL_EFFECT_MODE_SEPIA);
    EXPECT_EQ(values[V4L2_CID_COLORFX], V4L2_COLORFX_SEPIA);

    controls.SetSensitivity(200);
    EXPECT_EQ(values[V4L2_CID_ISO_SENSITIVITY_AUTO], V4L2_ISO_SENSITIVITY_MANUAL);
    EXPECT_EQ(values[V4L2_CID_ISO_SENSITIVITY], 1);
    controls.SetSensitivity(std::nullopt);
    EXPECT_EQ(values[V4L2_CID_ISO_SENSITIVITY_AUTO], V4L2_ISO_SENSITIVITY_AUTO);
}

}  // namespace
}  // namespace aidl::android::hardware::camera::mainline
