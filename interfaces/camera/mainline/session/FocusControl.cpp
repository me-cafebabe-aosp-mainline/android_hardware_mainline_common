/*
 * SPDX-FileCopyrightText: The LineageOS Project
 * SPDX-License-Identifier: Apache-2.0
 */

#define LOG_TAG "MainlineCamera_Focus"

#include "session/FocusControl.h"

#include <linux/videodev2.h>

#include <android-base/logging.h>

namespace aidl::android::hardware::camera::mainline {

namespace {

constexpr int kSettleFrames = 5;
constexpr int kTimeoutFrames = 90;

bool IsContinuous(uint8_t mode) {
    return mode == ANDROID_CONTROL_AF_MODE_CONTINUOUS_PICTURE ||
           mode == ANDROID_CONTROL_AF_MODE_CONTINUOUS_VIDEO;
}

uint8_t IdleState(uint8_t mode) {
    return IsContinuous(mode) ? ANDROID_CONTROL_AF_STATE_PASSIVE_FOCUSED
                              : ANDROID_CONTROL_AF_STATE_INACTIVE;
}

}  // namespace

FocusControl::FocusControl(ControlDevice* device, const FocusControls& controls)
    : device_(device), controls_(controls) {}

void FocusControl::Reset() {
    mode_.reset();
    state_ = ANDROID_CONTROL_AF_STATE_INACTIVE;
}

void FocusControl::Apply(uint8_t mode, uint8_t trigger) {
    if (!controls_.autofocus) return;
    const bool continuous = controls_.continuous && IsContinuous(mode);

    if (mode_ != mode) {
        mode_ = mode;
        if (moving() || !continuous) device_->SetControl(V4L2_CID_AUTO_FOCUS_STOP, 1);
        if (controls_.continuous) device_->SetControl(V4L2_CID_FOCUS_AUTO, continuous ? 1 : 0);
        state_ = IdleState(mode);
    }
    if (mode == ANDROID_CONTROL_AF_MODE_OFF) return;

    if (trigger == ANDROID_CONTROL_AF_TRIGGER_START) {
        if (continuous) {
            device_->SetControl(V4L2_CID_FOCUS_AUTO, 0);
            state_ = ANDROID_CONTROL_AF_STATE_FOCUSED_LOCKED;
            return;
        }
        scan_frames_ = 0;
        scan_seen_busy_ = false;
        state_ = device_->SetControl(V4L2_CID_AUTO_FOCUS_START, 1)
                         ? ANDROID_CONTROL_AF_STATE_ACTIVE_SCAN
                         : ANDROID_CONTROL_AF_STATE_NOT_FOCUSED_LOCKED;
    } else if (trigger == ANDROID_CONTROL_AF_TRIGGER_CANCEL) {
        if (continuous) {
            device_->SetControl(V4L2_CID_FOCUS_AUTO, 1);
        } else {
            device_->SetControl(V4L2_CID_AUTO_FOCUS_STOP, 1);
        }
        state_ = IdleState(mode);
    }
}

void FocusControl::Update() {
    if (state_ != ANDROID_CONTROL_AF_STATE_ACTIVE_SCAN) return;
    const int32_t status =
            device_->GetControl(V4L2_CID_AUTO_FOCUS_STATUS).value_or(V4L2_AUTO_FOCUS_STATUS_FAILED);
    ++scan_frames_;
    const bool busy = (status & V4L2_AUTO_FOCUS_STATUS_BUSY) != 0;
    scan_seen_busy_ |= busy;

    if (!busy && (scan_seen_busy_ || scan_frames_ >= kSettleFrames)) {
        state_ = (status & V4L2_AUTO_FOCUS_STATUS_REACHED)
                         ? ANDROID_CONTROL_AF_STATE_FOCUSED_LOCKED
                         : ANDROID_CONTROL_AF_STATE_NOT_FOCUSED_LOCKED;
    } else if (scan_frames_ >= kTimeoutFrames) {
        LOG(WARNING) << "autofocus did not finish";
        device_->SetControl(V4L2_CID_AUTO_FOCUS_STOP, 1);
        state_ = ANDROID_CONTROL_AF_STATE_NOT_FOCUSED_LOCKED;
    }
}

}  // namespace aidl::android::hardware::camera::mainline
