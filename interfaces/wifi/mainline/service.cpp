/*
 * SPDX-FileCopyrightText: The LineageOS Project
 * SPDX-License-Identifier: Apache-2.0
 */

// AOSP's Wi-Fi vendor service with ChipLibrary.cpp built in, and with one
// lookup replaced: the factory address.

#include <android-base/logging.h>
#include <android-base/properties.h>
#include <android/binder_manager.h>
#include <android/binder_process.h>
#include <signal.h>
#include <stdio.h>
#include <wifi_system/interface_tool.h>

#include "StationInterface.h"
#include "wifi.h"
#include "wifi_feature_flags.h"
#include "wifi_legacy_hal_factory.h"
#include "wifi_mode_controller.h"

using aidl::android::hardware::wifi::Wifi;
using aidl::android::hardware::wifi::feature_flags::WifiFeatureFlags;
using aidl::android::hardware::wifi::legacy_hal::WifiLegacyHalFactory;
using aidl::android::hardware::wifi::mode_controller::WifiModeController;

namespace {

using Address = std::array<uint8_t, ETH_ALEN>;

// All zeros, which is "unknown", unless <text> is an address
Address parseAddress(const std::string& text) {
    Address address = {};
    int end = 0;
    if (sscanf(text.c_str(), "%hhx:%hhx:%hhx:%hhx:%hhx:%hhx%n", &address[0], &address[1],
               &address[2], &address[3], &address[4], &address[5], &end) != ETH_ALEN ||
        end != static_cast<int>(text.size())) {
        return {};
    }
    return address;
}

class FactoryAddressInterfaceTool : public android::wifi_system::InterfaceTool {
  public:
    // Android keeps the first known answer for good, and asks again after an
    // unknown one.
    Address GetFactoryMacAddress(const char* interface) override {
        const std::string station = stationInterface();
        const std::string published = android::base::GetProperty("vendor.wifi.factory_address", "");
        Address address = published.empty() ? InterfaceTool::GetFactoryMacAddress(station.c_str())
                                            : parseAddress(published);
        // An interface beside the station needs another one. Bit 1 says that
        // it does not come from the manufacturer.
        if (interface != station && address != Address{}) {
            address[0] ^= (address[0] & 0x02) != 0 ? 0x04 : 0x02;
        }
        return address;
    }
};

}  // namespace

int main(int /*argc*/, char** argv) {
    signal(SIGPIPE, SIG_IGN);
    android::base::InitLogging(argv, android::base::LogdLogger(android::base::SYSTEM));

    ABinderProcess_setThreadPoolMaxThreadCount(1);

    const auto iface_tool = std::make_shared<FactoryAddressInterfaceTool>();
    auto service = ndk::SharedRefBase::make<Wifi>(
            iface_tool, std::make_shared<WifiLegacyHalFactory>(iface_tool),
            std::make_shared<WifiModeController>(), std::make_shared<WifiFeatureFlags>());
    const std::string instance = std::string(Wifi::descriptor) + "/default";
    CHECK_EQ(AServiceManager_addService(service->asBinder().get(), instance.c_str()), STATUS_OK)
            << "Failed to register the Wi-Fi vendor service";

    ABinderProcess_startThreadPool();
    ABinderProcess_joinThreadPool();
    return 0;
}
