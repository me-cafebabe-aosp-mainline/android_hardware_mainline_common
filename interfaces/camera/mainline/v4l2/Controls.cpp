/*
 * SPDX-FileCopyrightText: The LineageOS Project
 * SPDX-License-Identifier: Apache-2.0
 */

#define LOG_TAG "MainlineCamera_V4l2"

#include "v4l2/Controls.h"

#include <linux/videodev2.h>
#include <sys/ioctl.h>
#include <unistd.h>

#include <algorithm>
#include <cstdlib>
#include <numeric>

#include <android-base/logging.h>

namespace aidl::android::hardware::camera::mainline {

int Xioctl(int fd, unsigned request, void* arg) {
    return TEMP_FAILURE_RETRY(ioctl(fd, request, arg));
}

bool HasV4l2Control(int fd, uint32_t id) {
    v4l2_queryctrl query = {};
    query.id = id;
    return Xioctl(fd, VIDIOC_QUERYCTRL, &query) == 0 && !(query.flags & V4L2_CTRL_FLAG_DISABLED);
}

std::optional<ControlRange> GetV4l2ControlRange(int fd, uint32_t id) {
    v4l2_queryctrl query = {};
    query.id = id;
    if (Xioctl(fd, VIDIOC_QUERYCTRL, &query) != 0 || (query.flags & V4L2_CTRL_FLAG_DISABLED)) {
        return std::nullopt;
    }
    return ControlRange{query.minimum, query.maximum, query.step, query.default_value};
}

std::vector<ControlMenuItem> GetV4l2ControlMenu(int fd, uint32_t id) {
    std::vector<ControlMenuItem> items;
    const auto range = GetV4l2ControlRange(fd, id);
    if (!range.has_value()) return items;
    for (int32_t index = range->minimum; index <= range->maximum; index++) {
        v4l2_querymenu menu = {};
        menu.id = id;
        menu.index = index;
        if (Xioctl(fd, VIDIOC_QUERYMENU, &menu) == 0) items.push_back({index, menu.value});
    }
    return items;
}

std::optional<int32_t> GetV4l2Control(int fd, uint32_t id) {
    v4l2_control control = {};
    control.id = id;
    if (Xioctl(fd, VIDIOC_G_CTRL, &control) != 0) return std::nullopt;
    return control.value;
}

bool SetV4l2Control(int fd, const char* name, uint32_t id, int32_t value) {
    v4l2_control control = {};
    control.id = id;
    control.value = value;
    if (Xioctl(fd, VIDIOC_S_CTRL, &control) != 0) {
        PLOG(WARNING) << name << ": failed to set control 0x" << std::hex << id << " to "
                      << std::dec << value;
        return false;
    }
    return true;
}

ControlDevice* ChainedControls::Owner(uint32_t id) {
    for (auto* device : devices_) {
        if (device->HasControl(id)) return device;
    }
    return nullptr;
}

std::optional<int32_t> ChainedControls::GetControl(uint32_t id) {
    auto* device = Owner(id);
    return device != nullptr ? device->GetControl(id) : std::nullopt;
}

bool ChainedControls::SetControl(uint32_t id, int32_t value) {
    auto* device = Owner(id);
    return device != nullptr && device->SetControl(id, value);
}

std::optional<ControlRange> ChainedControls::GetControlRange(uint32_t id) {
    auto* device = Owner(id);
    return device != nullptr ? device->GetControlRange(id) : std::nullopt;
}

std::vector<ControlMenuItem> ChainedControls::GetControlMenu(uint32_t id) {
    auto* device = Owner(id);
    return device != nullptr ? device->GetControlMenu(id) : std::vector<ControlMenuItem>{};
}

ImageControls ProbeImageControls(ControlDevice& device) {
    ImageControls controls;

    const auto bias = device.GetControlMenu(V4L2_CID_AUTO_EXPOSURE_BIAS);
    int64_t step = 0;
    for (const auto& item : bias) step = std::gcd(step, std::llabs(item.value));
    if (step > 0 && step <= INT32_MAX) {
        for (const auto& item : bias) {
            controls.exposure_bias[static_cast<int32_t>(item.value / step)] = item.index;
        }
        const auto& steps = controls.exposure_bias;
        const bool even = static_cast<int64_t>(steps.rbegin()->first) - steps.begin()->first + 1 ==
                          static_cast<int64_t>(steps.size());
        if (even && steps.count(0) != 0 && step <= 500 && steps.begin()->first * step <= -2000 &&
            steps.rbegin()->first * step >= 2000) {
            controls.exposure_step = static_cast<int32_t>(step);
        } else {
            controls.exposure_bias.clear();
        }
    }

    for (const auto& item : device.GetControlMenu(V4L2_CID_AUTO_N_PRESET_WHITE_BALANCE)) {
        controls.white_balance_presets.push_back(item.index);
    }
    for (const auto& item : device.GetControlMenu(V4L2_CID_COLORFX)) {
        controls.color_effects.push_back(item.index);
    }
    if (device.HasControl(V4L2_CID_ISO_SENSITIVITY_AUTO)) {
        const auto menu = device.GetControlMenu(V4L2_CID_ISO_SENSITIVITY);
        const bool scaled = std::all_of(menu.begin(), menu.end(),
                                        [](const auto& item) { return item.value >= 10000; });
        for (const auto& item : menu) {
            controls.sensitivities[static_cast<int32_t>(item.value / (scaled ? 1000 : 1))] =
                    item.index;
        }
    }
    return controls;
}

FocusControls ProbeFocusControls(ControlDevice& device) {
    FocusControls focus;
    focus.autofocus = device.HasControl(V4L2_CID_AUTO_FOCUS_START) &&
                      device.HasControl(V4L2_CID_AUTO_FOCUS_STOP) &&
                      device.HasControl(V4L2_CID_AUTO_FOCUS_STATUS);
    if (!focus.autofocus) return focus;
    focus.continuous = device.HasControl(V4L2_CID_FOCUS_AUTO);
    return focus;
}

}  // namespace aidl::android::hardware::camera::mainline
