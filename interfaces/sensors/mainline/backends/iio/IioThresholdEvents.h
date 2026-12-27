/*
 * SPDX-FileCopyrightText: The LineageOS Project
 * SPDX-License-Identifier: Apache-2.0
 */

#pragma once

#include <android-base/unique_fd.h>

#include <functional>
#include <memory>
#include <string>
#include <thread>

namespace aidl::android::hardware::sensors::mainline {

/*
 * Reads the threshold events of one IIO channel on a thread of its own, from
 * construction to destruction. The kernel can wake the system for them.
 */
class IioThresholdEvents {
  public:
    // Called on the thread: `on_start` once the event is enabled and for an
    // event without a direction, `on_event` for every crossing.
    using StartCallback = std::function<void()>;
    using EventCallback = std::function<void(bool rising)>;

    // Returns nullptr when the driver does not deliver the event.
    static std::unique_ptr<IioThresholdEvents> Start(const std::string& dev_node,
                                                     const std::string& enable_attribute,
                                                     StartCallback on_start,
                                                     EventCallback on_event);
    ~IioThresholdEvents();

    IioThresholdEvents(const IioThresholdEvents&) = delete;
    IioThresholdEvents& operator=(const IioThresholdEvents&) = delete;

  private:
    IioThresholdEvents() = default;

    void Run(const StartCallback& on_start, const EventCallback& on_event);

    std::string enable_attribute_;
    ::android::base::unique_fd event_fd_;
    ::android::base::unique_fd stop_fd_;
    std::thread thread_;
};

}  // namespace aidl::android::hardware::sensors::mainline
