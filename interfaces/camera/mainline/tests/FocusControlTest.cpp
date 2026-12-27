/*
 * SPDX-FileCopyrightText: The LineageOS Project
 * SPDX-License-Identifier: Apache-2.0
 */

#include <linux/videodev2.h>

#include <gtest/gtest.h>
#include <system/camera_metadata.h>

#include "session/FocusControl.h"
#include "tests/FakeVideoDevice.h"

namespace aidl::android::hardware::camera::mainline {
namespace {

FakeVideoDevice Lens() {
    FakeVideoDevice device({}, {});
    for (const uint32_t id : {V4L2_CID_AUTO_FOCUS_START, V4L2_CID_AUTO_FOCUS_STOP,
                              V4L2_CID_AUTO_FOCUS_STATUS, V4L2_CID_FOCUS_AUTO}) {
        device.controls()[id] = 0;
    }
    return device;
}

TEST(FocusControlTest, FixedFocus) {
    FakeVideoDevice device({}, {});
    FocusControl focus(&device, {});
    focus.Apply(ANDROID_CONTROL_AF_MODE_AUTO, ANDROID_CONTROL_AF_TRIGGER_START);
    EXPECT_EQ(focus.state(), ANDROID_CONTROL_AF_STATE_INACTIVE);
}

TEST(FocusControlTest, Scan) {
    FakeVideoDevice device = Lens();
    FocusControl focus(&device, ProbeFocusControls(device));
    focus.Apply(ANDROID_CONTROL_AF_MODE_AUTO, ANDROID_CONTROL_AF_TRIGGER_START);
    EXPECT_TRUE(focus.moving());

    device.controls()[V4L2_CID_AUTO_FOCUS_STATUS] = V4L2_AUTO_FOCUS_STATUS_BUSY;
    focus.Update();
    EXPECT_TRUE(focus.moving());
    device.controls()[V4L2_CID_AUTO_FOCUS_STATUS] = V4L2_AUTO_FOCUS_STATUS_REACHED;
    focus.Update();
    EXPECT_EQ(focus.state(), ANDROID_CONTROL_AF_STATE_FOCUSED_LOCKED);

    focus.Apply(ANDROID_CONTROL_AF_MODE_CONTINUOUS_PICTURE, ANDROID_CONTROL_AF_TRIGGER_IDLE);
    EXPECT_EQ(device.controls()[V4L2_CID_FOCUS_AUTO], 1);
    EXPECT_EQ(focus.state(), ANDROID_CONTROL_AF_STATE_PASSIVE_FOCUSED);
}

TEST(FocusControlTest, LockAndCancelContinuous) {
    FakeVideoDevice device = Lens();
    FocusControl focus(&device, ProbeFocusControls(device));
    focus.Apply(ANDROID_CONTROL_AF_MODE_CONTINUOUS_PICTURE, ANDROID_CONTROL_AF_TRIGGER_START);
    EXPECT_EQ(device.controls()[V4L2_CID_FOCUS_AUTO], 0);
    EXPECT_EQ(focus.state(), ANDROID_CONTROL_AF_STATE_FOCUSED_LOCKED);
    focus.Apply(ANDROID_CONTROL_AF_MODE_CONTINUOUS_PICTURE, ANDROID_CONTROL_AF_TRIGGER_CANCEL);
    EXPECT_EQ(device.controls()[V4L2_CID_FOCUS_AUTO], 1);
    EXPECT_EQ(focus.state(), ANDROID_CONTROL_AF_STATE_PASSIVE_FOCUSED);
}

TEST(FocusControlTest, StopDoesNotEndContinuous) {
    FakeVideoDevice device = Lens();
    FocusControl focus(&device, ProbeFocusControls(device));
    focus.Apply(ANDROID_CONTROL_AF_MODE_CONTINUOUS_PICTURE, ANDROID_CONTROL_AF_TRIGGER_IDLE);
    focus.Apply(ANDROID_CONTROL_AF_MODE_CONTINUOUS_VIDEO, ANDROID_CONTROL_AF_TRIGGER_IDLE);
    EXPECT_EQ(device.controls()[V4L2_CID_FOCUS_AUTO], 1);
    EXPECT_EQ(device.controls()[V4L2_CID_AUTO_FOCUS_STOP], 0);

    focus.Apply(ANDROID_CONTROL_AF_MODE_AUTO, ANDROID_CONTROL_AF_TRIGGER_IDLE);
    EXPECT_EQ(device.controls()[V4L2_CID_FOCUS_AUTO], 0);
    EXPECT_EQ(device.controls()[V4L2_CID_AUTO_FOCUS_STOP], 1);
}

TEST(FocusControlTest, ScanThatNeverEnds) {
    FakeVideoDevice device = Lens();
    FocusControl focus(&device, ProbeFocusControls(device));
    focus.Apply(ANDROID_CONTROL_AF_MODE_AUTO, ANDROID_CONTROL_AF_TRIGGER_START);
    device.controls()[V4L2_CID_AUTO_FOCUS_STATUS] = V4L2_AUTO_FOCUS_STATUS_BUSY;
    for (int frame = 0; frame < 200; ++frame) focus.Update();
    EXPECT_EQ(focus.state(), ANDROID_CONTROL_AF_STATE_NOT_FOCUSED_LOCKED);
}

}  // namespace
}  // namespace aidl::android::hardware::camera::mainline
