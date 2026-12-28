/*
 * SPDX-FileCopyrightText: The LineageOS Project
 * SPDX-License-Identifier: Apache-2.0
 */

#pragma once

#include <android-base/properties.h>

#include <string>

// The interface the driver makes by itself. AOSP's service uses the same
// property and default for its first interface.
inline std::string stationInterface() {
    return android::base::GetProperty("wifi.interface", "wlan0");
}
