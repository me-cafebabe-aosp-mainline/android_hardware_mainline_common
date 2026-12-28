/*
 * SPDX-FileCopyrightText: The LineageOS Project
 * SPDX-License-Identifier: Apache-2.0
 */

// What AOSP's service expects from a chip vendor's library, on top of cfg80211.
// It finds the interfaces, adds and removes the hotspot's, sets the country code
// and says what the driver can do. The service reports everything else as
// unsupported.

#include <android-base/logging.h>
#include <android-base/unique_fd.h>
#include <hardware_legacy/wifi_hal.h>
#include <linux/ethtool.h>
#include <linux/nl80211.h>
#include <linux/sockios.h>
#include <net/ethernet.h>
#include <net/if.h>
#include <netlink/genl/ctrl.h>
#include <netlink/genl/genl.h>
#include <stdio.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <wifi_system/interface_tool.h>

#include <array>
#include <condition_variable>
#include <functional>
#include <mutex>
#include <optional>
#include <set>
#include <string>
#include <vector>

#include "StationInterface.h"

namespace {

using Address = std::array<uint8_t, ETH_ALEN>;

struct Hal {
    std::mutex mutex;
    std::condition_variable stop_requested;
    bool stopping = false;
} hal;

// The station and every interface used for a hotspot so far. The service's
// interface handles point to these names, so none is ever removed.
std::set<std::string> names;
// Those of them that were added here
std::set<std::string> added;
// The station's address while a hotspot has its interface
std::optional<Address> station_address;

using Attributes = std::array<nlattr*, NL80211_ATTR_MAX + 1>;

int passAttributes(nl_msg* message, void* use) {
    Attributes attributes;
    if (genlmsg_parse(nlmsg_hdr(message), 0, attributes.data(), NL80211_ATTR_MAX, nullptr) == 0) {
        (*static_cast<const std::function<void(const Attributes&)>*>(use))(attributes);
    }
    return NL_SKIP;
}

// Sends one nl80211 command and waits for the kernel to be done with it. <fill>
// adds the attributes. With <use>, asks for a dump and passes each part of it on.
bool sendCommand(uint8_t command, const std::function<bool(nl_msg*)>& fill,
                 std::function<void(const Attributes&)> use = nullptr) {
    nl_sock* socket = nl_socket_alloc();
    nl_msg* message = nlmsg_alloc();
    int family = -1;
    if (socket != nullptr && message != nullptr && genl_connect(socket) == 0) {
        family = genl_ctrl_resolve(socket, NL80211_GENL_NAME);
    }
    const int flags = use ? NLM_F_DUMP : 0;
    if (use) nl_socket_modify_cb(socket, NL_CB_VALID, NL_CB_CUSTOM, passAttributes, &use);
    const bool done = family >= 0 &&
                      genlmsg_put(message, NL_AUTO_PORT, NL_AUTO_SEQ, family, 0, flags, command,
                                  0) != nullptr &&
                      fill(message) && nl_send_auto(socket, message) >= 0 &&
                      (use ? nl_recvmsgs_default(socket) : nl_wait_for_ack(socket)) == 0;
    nlmsg_free(message);
    nl_socket_free(socket);
    return done;
}

bool interfaceIoctl(const std::string& name, unsigned int command, ifreq* request) {
    strlcpy(request->ifr_name, name.c_str(), sizeof(request->ifr_name));
    android::base::unique_fd fd(socket(AF_INET, SOCK_DGRAM | SOCK_CLOEXEC, 0));
    return fd >= 0 && ioctl(fd, command, request) == 0;
}

std::optional<Address> getAddress(const std::string& name) {
    ifreq request = {};
    if (!interfaceIoctl(name, SIOCGIFHWADDR, &request)) return std::nullopt;
    Address address;
    memcpy(address.data(), request.ifr_hwaddr.sa_data, address.size());
    return address;
}

wifi_error initialize(wifi_handle* handle) {
    std::lock_guard<std::mutex> lock(hal.mutex);
    hal.stopping = false;
    *handle = reinterpret_cast<wifi_handle>(&hal);
    return WIFI_SUCCESS;
}

// The service runs this on a thread of its own until cleanup().
void eventLoop(wifi_handle) {
    std::unique_lock<std::mutex> lock(hal.mutex);
    hal.stop_requested.wait(lock, [] { return hal.stopping; });
}

void cleanup(wifi_handle handle, wifi_cleaned_up_handler cleaned_up) {
    {
        std::lock_guard<std::mutex> lock(hal.mutex);
        hal.stopping = true;
    }
    hal.stop_requested.notify_all();
    cleaned_up(handle);
}

wifi_error getInterfaces(wifi_handle, int* count, wifi_interface_handle** handles) {
    static std::vector<wifi_interface_handle> present;
    present.clear();
    names.insert(stationInterface());
    for (const std::string& name : names) {
        if (if_nametoindex(name.c_str()) == 0) continue;
        present.push_back(reinterpret_cast<wifi_interface_handle>(const_cast<std::string*>(&name)));
    }
    *count = present.size();
    *handles = present.data();
    return WIFI_SUCCESS;
}

const std::string& nameOf(wifi_interface_handle handle) {
    return *reinterpret_cast<const std::string*>(handle);
}

wifi_error getInterfaceName(wifi_interface_handle handle, char* name, size_t size) {
    if (strlcpy(name, nameOf(handle).c_str(), size) >= size) return WIFI_ERROR_INVALID_ARGS;
    return WIFI_SUCCESS;
}

bool hasEnabledChannel(nlattr* band) {
    std::array<nlattr*, NL80211_BAND_ATTR_MAX + 1> attributes;
    if (nla_parse_nested(attributes.data(), NL80211_BAND_ATTR_MAX, band, nullptr) != 0 ||
        attributes[NL80211_BAND_ATTR_FREQS] == nullptr) {
        return false;
    }
    nlattr* channel;
    int left;
    nla_for_each_nested(channel, attributes[NL80211_BAND_ATTR_FREQS], left) {
        if (nla_find(static_cast<nlattr*>(nla_data(channel)), nla_len(channel),
                     NL80211_FREQUENCY_ATTR_DISABLED) == nullptr) {
            return true;
        }
    }
    return false;
}

// Only what the driver says about itself
wifi_error getFeatures(wifi_interface_handle handle, feature_set* features) {
    const unsigned int index = if_nametoindex(nameOf(handle).c_str());
    feature_set found = WIFI_FEATURE_INFRA;
    const bool done = sendCommand(
            NL80211_CMD_GET_WIPHY,
            [index](nl_msg* message) {
                return nla_put_u32(message, NL80211_ATTR_IFINDEX, index) == 0 &&
                       nla_put_flag(message, NL80211_ATTR_SPLIT_WIPHY_DUMP) == 0;
            },
            [&found](const Attributes& attributes) {
                if (attributes[NL80211_ATTR_TDLS_SUPPORT] != nullptr) found |= WIFI_FEATURE_TDLS;
                if (nlattr* ssids = attributes[NL80211_ATTR_MAX_NUM_SCHED_SCAN_SSIDS];
                    ssids != nullptr && nla_get_u8(ssids) > 0) {
                    found |= WIFI_FEATURE_PNO;
                }
                if (nlattr* flags = attributes[NL80211_ATTR_FEATURE_FLAGS];
                    flags != nullptr &&
                    (nla_get_u32(flags) & NL80211_FEATURE_SCAN_RANDOM_MAC_ADDR) != 0) {
                    found |= WIFI_FEATURE_SCAN_RAND;
                }
                if (attributes[NL80211_ATTR_WIPHY_BANDS] == nullptr) return;
                nlattr* band;
                int left;
                nla_for_each_nested(band, attributes[NL80211_ATTR_WIPHY_BANDS], left) {
                    if (nla_type(band) == NL80211_BAND_5GHZ && hasEnabledChannel(band)) {
                        found |= WIFI_FEATURE_INFRA_5G;
                    }
                }
            });
    if (!done) return WIFI_ERROR_UNKNOWN;
    *features = found;
    return WIFI_SUCCESS;
}

// The service claims a packet filter for every device, so Android asks about
// it. Version 0 is none.
wifi_error getPacketFilter(wifi_interface_handle, u32* version, u32* size) {
    *version = 0;
    *size = 0;
    return WIFI_SUCCESS;
}

std::optional<ethtool_drvinfo> getDriverInfo(wifi_interface_handle handle) {
    ethtool_drvinfo info = {.cmd = ETHTOOL_GDRVINFO};
    ifreq request = {};
    request.ifr_data = reinterpret_cast<char*>(&info);
    if (!interfaceIoctl(nameOf(handle), SIOCETHTOOL, &request)) return std::nullopt;
    return info;
}

wifi_error getDriverVersion(wifi_interface_handle handle, char* buffer, int size) {
    const auto info = getDriverInfo(handle);
    if (!info) return WIFI_ERROR_UNKNOWN;
    snprintf(buffer, size, "%s %s", info->driver, info->version);
    return WIFI_SUCCESS;
}

// The kernel says "N/A" for a driver that does not tell
wifi_error getFirmwareVersion(wifi_interface_handle handle, char* buffer, int size) {
    const auto info = getDriverInfo(handle);
    if (!info) return WIFI_ERROR_UNKNOWN;
    snprintf(buffer, size, "%s", info->fw_version);
    return WIFI_SUCCESS;
}

// The service asks for every interface it is going to use, also for one that
// is there already.
wifi_error createInterface(wifi_handle, const char* name, wifi_interface_type type) {
    const std::string station = stationInterface();
    if (if_nametoindex(name) != 0) {
        // Android gives a hotspot a random address
        if (type == WIFI_INTERFACE_TYPE_AP && name == station) station_address = getAddress(name);
        names.insert(name);
        return WIFI_SUCCESS;
    }
    if (type != WIFI_INTERFACE_TYPE_AP) return WIFI_ERROR_NOT_SUPPORTED;

    const unsigned int index = if_nametoindex(station.c_str());
    const bool done = index != 0 && sendCommand(NL80211_CMD_NEW_INTERFACE, [&](nl_msg* message) {
                          return nla_put_u32(message, NL80211_ATTR_IFINDEX, index) == 0 &&
                                 nla_put_string(message, NL80211_ATTR_IFNAME, name) == 0 &&
                                 nla_put_u32(message, NL80211_ATTR_IFTYPE, NL80211_IFTYPE_AP) == 0;
                      });
    if (!done) return WIFI_ERROR_UNKNOWN;
    names.insert(name);
    added.insert(name);
    return WIFI_SUCCESS;
}

wifi_error deleteInterface(wifi_handle, const char* name) {
    if (station_address && name == stationInterface()) {
        android::wifi_system::InterfaceTool tool;
        if (!tool.SetUpState(name, false) || !tool.SetMacAddress(name, *station_address)) {
            LOG(ERROR) << "Can not give " << name << " its address back";
        }
        station_address.reset();
    }
    if (added.erase(name) == 0) return WIFI_SUCCESS;

    const unsigned int index = if_nametoindex(name);
    const bool done =
            index == 0 || sendCommand(NL80211_CMD_DEL_INTERFACE, [index](nl_msg* message) {
                return nla_put_u32(message, NL80211_ATTR_IFINDEX, index) == 0;
            });
    return done ? WIFI_SUCCESS : WIFI_ERROR_UNKNOWN;
}

// Android fails a 5 GHz hotspot when this does.
wifi_error setCountryCode(wifi_interface_handle, const char* code) {
    const bool done = sendCommand(NL80211_CMD_REQ_SET_REG, [code](nl_msg* message) {
        return nla_put_string(message, NL80211_ATTR_REG_ALPHA2, code) == 0;
    });
    return done ? WIFI_SUCCESS : WIFI_ERROR_UNKNOWN;
}

}  // namespace

wifi_error init_wifi_vendor_hal_func_table(wifi_hal_fn* fn) {
    fn->wifi_initialize = initialize;
    fn->wifi_event_loop = eventLoop;
    fn->wifi_cleanup = cleanup;
    fn->wifi_get_ifaces = getInterfaces;
    fn->wifi_get_iface_name = getInterfaceName;
    fn->wifi_get_supported_feature_set = getFeatures;
    fn->wifi_get_packet_filter_capabilities = getPacketFilter;
    fn->wifi_get_driver_version = getDriverVersion;
    fn->wifi_get_firmware_version = getFirmwareVersion;
    fn->wifi_virtual_interface_create = createInterface;
    fn->wifi_virtual_interface_delete = deleteInterface;
    fn->wifi_set_country_code = setCountryCode;
    return WIFI_SUCCESS;
}
