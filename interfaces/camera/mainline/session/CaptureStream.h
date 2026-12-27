/*
 * SPDX-FileCopyrightText: The LineageOS Project
 * SPDX-License-Identifier: Apache-2.0
 */

#pragma once

#include <memory>
#include <optional>
#include <vector>

#include <android-base/result.h>
#include <android-base/unique_fd.h>

#include "camera_hal_mainline/Scaler.h"
#include "convert/Image.h"
#include "device/StreamPlanner.h"
#include "isp/Isp3A.h"
#include "isp/SoftIsp.h"
#include "session/DeviceControls.h"
#include "session/FocusControl.h"
#include "session/PipelineController.h"
#include "session/RequestSettings.h"
#include "v4l2/VideoDevice.h"

namespace aidl::android::hardware::camera::mainline {

// The capture device of a session: streams in the capture mode of the
// current stream configuration and turns frames into I420 images.
class CaptureStream {
  public:
    // `pipeline` is set for a sensor behind a media controller; the pipeline
    // is configured before the video node, and the sensor gets the camera
    // controls. Raw Bayer capture modes go through the software ISP, with
    // `black_level` (see SoftIsp).
    CaptureStream(std::unique_ptr<VideoDevice> device,
                  std::unique_ptr<PipelineController> pipeline = nullptr,
                  std::optional<int> black_level = std::nullopt, const FocusControls& focus = {});
    ~CaptureStream();

    // Sets the capture mode for the next frames. Stops streaming; the next
    // Capture() starts again.
    void Configure(const CaptureMode& mode);

    // Applies the settings of a request, (re)starting streaming if needed
    // (e.g. the frame interval has to change).
    ::android::base::Result<void> Prepare(const RequestSettings& settings);

    // Waits for the next usable frame and converts it into `image`. Returns
    // its CLOCK_BOOTTIME timestamp. Frames the driver flags as corrupt or
    // that fail to decode are skipped, and so are frames that started before
    // `not_before_ns` (CLOCK_MONOTONIC, e.g. before the flash came on).
    // ENODEV means the device is gone.
    // With `keep`, a frame a Scaler can read stays in its capture buffer
    // instead: see kept().
    ::android::base::Result<int64_t> Capture(I420Image* image, int64_t not_before_ns = 0,
                                             bool keep = false);

    // Takes a JPEG of `size` with the sensor's still capture into `jpeg`,
    // decoded into `image` as well, and returns its timestamp like Capture().
    // Stops streaming; the next Prepare() starts again.
    ::android::base::Result<int64_t> CaptureStill(const RequestSettings& settings, Size size,
                                                  I420Image* image, std::vector<uint8_t>* jpeg);

    // The frame Capture() kept, until ReleaseKept(); nullptr when it was
    // converted.
    const DmabufImage* kept() const { return kept_.has_value() ? &*kept_ : nullptr; }
    // Converts the kept frame into `image`, once. True when there is none.
    bool ConvertKept(I420Image* image);
    void ReleaseKept();

    void Stop();

    // ANDROID_CONTROL_AF_STATE and whether the lens is moving.
    const FocusControl& focus() const { return focus_; }

    // Size of the captured frames.
    Size size() const { return frame_size_; }

  private:
    void ApplyControls(const RequestSettings& settings);
    bool Keep(const CapturedFrame& frame);

    std::unique_ptr<VideoDevice> device_;
    std::unique_ptr<PipelineController> pipeline_;
    ControlDevice* const sensor_;
    DeviceControls controls_;
    FocusControl focus_;
    // For raw Bayer capture modes.
    SoftIsp isp_;
    Isp3A isp_3a_;
    bool raw_ = false;
    // Differs from the mode's size when a pipeline stage scales.
    Size frame_size_;
    CaptureMode mode_;
    std::optional<CaptureFormat> format_;
    // Set by Configure(). A still keeps the locks and the focus.
    bool reset_controls_ = true;
    Fraction interval_;
    std::optional<DmabufImage> kept_;
    CapturedFrame kept_frame_;
    bool kept_converted_ = false;
    std::vector<::android::base::unique_fd> exported_;
};

}  // namespace aidl::android::hardware::camera::mainline
