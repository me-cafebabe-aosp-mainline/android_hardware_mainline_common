/*
 * SPDX-FileCopyrightText: The LineageOS Project
 * SPDX-License-Identifier: Apache-2.0
 */

#define LOG_TAG "MainlineSensorsIio"

#include "IioThresholdEvents.h"

#include <android-base/logging.h>
#include <libsensors_common/Sysfs.h>

#include <fcntl.h>
#include <linux/iio/events.h>
#include <linux/iio/types.h>
#include <poll.h>
#include <pthread.h>
#include <sys/eventfd.h>
#include <sys/ioctl.h>
#include <unistd.h>

#include <cerrno>
#include <cstring>

namespace aidl::android::hardware::sensors::mainline {

std::unique_ptr<IioThresholdEvents> IioThresholdEvents::Start(const std::string& dev_node,
                                                              const std::string& enable_attribute,
                                                              StartCallback on_start,
                                                              EventCallback on_event) {
    ::android::base::unique_fd dev_fd(open(dev_node.c_str(), O_RDONLY | O_CLOEXEC));
    if (!dev_fd.ok()) {
        PLOG(WARNING) << "Cannot open " << dev_node;
        return nullptr;
    }
    int event_fd = -1;
    if (ioctl(dev_fd.get(), IIO_GET_EVENT_FD_IOCTL, &event_fd) != 0 || event_fd < 0) {
        PLOG(WARNING) << "No event descriptor from " << dev_node;
        return nullptr;
    }

    std::unique_ptr<IioThresholdEvents> events(new IioThresholdEvents());
    events->event_fd_.reset(event_fd);
    events->stop_fd_.reset(eventfd(0, EFD_CLOEXEC));
    if (!events->stop_fd_.ok()) {
        PLOG(ERROR) << "eventfd() failed";
        return nullptr;
    }
    if (!sysfs::WriteInt(enable_attribute, 1)) {
        PLOG(WARNING) << "Cannot enable " << enable_attribute;
        return nullptr;
    }
    events->enable_attribute_ = enable_attribute;
    events->thread_ = std::thread(&IioThresholdEvents::Run, events.get(), std::move(on_start),
                                  std::move(on_event));
    return events;
}

IioThresholdEvents::~IioThresholdEvents() {
    if (!thread_.joinable()) {
        return;
    }
    const uint64_t value = 1;
    TEMP_FAILURE_RETRY(write(stop_fd_.get(), &value, sizeof(value)));
    thread_.join();
    if (!sysfs::WriteInt(enable_attribute_, 0)) {
        PLOG(ERROR) << "Cannot disable " << enable_attribute_;
    }
}

void IioThresholdEvents::Run(const StartCallback& on_start, const EventCallback& on_event) {
    pthread_setname_np(pthread_self(), "iio-events");
    on_start();
    pollfd fds[] = {
            {.fd = stop_fd_.get(), .events = POLLIN, .revents = 0},
            {.fd = event_fd_.get(), .events = POLLIN, .revents = 0},
    };
    while (true) {
        if (TEMP_FAILURE_RETRY(poll(fds, std::size(fds), -1)) < 0) {
            PLOG(ERROR) << "poll() failed";
            return;
        }
        if (fds[0].revents != 0) {
            return;
        }
        iio_event_data event;
        const ssize_t size = TEMP_FAILURE_RETRY(read(event_fd_.get(), &event, sizeof(event)));
        if (size != static_cast<ssize_t>(sizeof(event))) {
            PLOG(ERROR) << "Cannot read an event";
            return;
        }
        const auto direction = IIO_EVENT_CODE_EXTRACT_DIR(event.id);
        if (direction == IIO_EV_DIR_RISING || direction == IIO_EV_DIR_FALLING) {
            on_event(direction == IIO_EV_DIR_RISING);
        } else {
            on_start();
        }
    }
}

}  // namespace aidl::android::hardware::sensors::mainline
