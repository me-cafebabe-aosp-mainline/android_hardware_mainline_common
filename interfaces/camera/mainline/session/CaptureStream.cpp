/*
 * SPDX-FileCopyrightText: The LineageOS Project
 * SPDX-License-Identifier: Apache-2.0
 */

#define LOG_TAG "MainlineCamera_Capture"

#include "session/CaptureStream.h"

#include <linux/videodev2.h>
#include <time.h>

#include <algorithm>
#include <cerrno>
#include <utility>

#include <android-base/logging.h>
#include <android-base/scopeguard.h>

#include "convert/FormatConverter.h"
#include "device/CameraDescription.h"
#include "v4l2/PixelFormats.h"

namespace aidl::android::hardware::camera::mainline {

namespace {

using ::android::base::Error;
using ::android::base::Result;

// Frames to skip at most (corrupt or undecodable) before giving up on a
// request.
constexpr int kMaxSkippedFrames = 4;
// Frames older than requested to skip at most (frames queued before the flash
// came on, plus its settling time).
constexpr int kMaxStaleFrames = 30;

// Shortest time to wait for a frame; some devices take a while to deliver the
// first one after streaming starts.
constexpr std::chrono::milliseconds kMinFrameTimeout{1500};

constexpr std::chrono::milliseconds kStillTimeout{3000};

int64_t Now(clockid_t clock) {
    timespec ts;
    clock_gettime(clock, &ts);
    return static_cast<int64_t>(ts.tv_sec) * 1'000'000'000LL + ts.tv_nsec;
}

int64_t BoottimeTimestamp(const CapturedFrame& frame) {
    const int64_t now = Now(CLOCK_BOOTTIME);
    // V4L2 uses CLOCK_MONOTONIC, Android CLOCK_BOOTTIME.
    return frame.timestamp_ns > 0 ? frame.timestamp_ns + (now - Now(CLOCK_MONOTONIC)) : now;
}

bool SameInterval(const Fraction& a, const Fraction& b) {
    return static_cast<uint64_t>(a.numerator) * b.denominator ==
           static_cast<uint64_t>(b.numerator) * a.denominator;
}

}  // namespace

CaptureStream::CaptureStream(std::unique_ptr<VideoDevice> device,
                             std::unique_ptr<PipelineController> pipeline,
                             std::optional<int> black_level, const FocusControls& focus)
    : device_(std::move(device)),
      pipeline_(std::move(pipeline)),
      sensor_(pipeline_ != nullptr ? pipeline_->controls()
                                   : static_cast<ControlDevice*>(device_.get())),
      controls_(sensor_),
      focus_(sensor_, focus),
      isp_(black_level),
      isp_3a_(sensor_) {}

CaptureStream::~CaptureStream() {
    Stop();
}

void CaptureStream::Configure(const CaptureMode& mode) {
    Stop();
    mode_ = mode;
    frame_size_ = mode.size;
    format_.reset();
    reset_controls_ = true;
    interval_ = {};
    raw_ = IsIspPixelFormat(mode.fourcc);
}

Result<void> CaptureStream::Prepare(const RequestSettings& settings) {
    const Fraction target = ChooseFrameInterval(mode_.intervals, settings.fps_range[1]);

    if (!device_->IsStreaming() || !SameInterval(target, interval_)) {
        Stop();
        if (!format_.has_value()) {
            frame_size_ = mode_.size;
            if (pipeline_ != nullptr) {
                auto size = pipeline_->Configure(mode_.fourcc, mode_.size);
                if (!size.ok()) return size.error();
                frame_size_ = *size;
            }
            auto format = device_->SetFormat(mode_.fourcc, static_cast<uint32_t>(frame_size_.width),
                                             static_cast<uint32_t>(frame_size_.height));
            if (!format.ok()) return format.error();
            format_ = *format;
        }
        if (std::exchange(reset_controls_, false)) {
            controls_.Reset();
            focus_.Reset();
        }
        // Behind a media controller the sensor sets the pace.
        auto applied = pipeline_ != nullptr ? pipeline_->SetFrameInterval(target)
                                            : device_->SetFrameInterval(target);
        if (applied.ok()) {
            LOG(DEBUG) << device_->Info().name << ": frame interval " << applied->numerator << "/"
                       << applied->denominator;
        } else {
            LOG(DEBUG) << applied.error().message();
        }
        interval_ = target;
        if (auto started = device_->StartStreaming(kPipelineMaxDepth); !started.ok()) {
            return started.error();
        }
        if (raw_) isp_3a_.Start();
        LOG(INFO) << device_->Info().name << ": capturing " << FourccToString(mode_.fourcc) << " "
                  << frame_size_.width << "x" << frame_size_.height << " at "
                  << target.denominator / std::max(target.numerator, 1u) << " fps";
    }

    controls_.SetConstantFrameRate(settings.fps_range[0] == settings.fps_range[1]);
    ApplyControls(settings);
    isp_3a_.SetLocks(settings.ae_lock, settings.awb_lock);
    focus_.Apply(settings.af_mode, settings.af_trigger);
    return {};
}

void CaptureStream::ApplyControls(const RequestSettings& settings) {
    controls_.SetAeLock(settings.ae_lock);
    controls_.SetAwbLock(settings.awb_lock);
    controls_.SetExposureCompensation(settings.exposure_compensation);
    controls_.SetAwbMode(settings.awb_mode);
    controls_.SetEffectMode(settings.effect_mode);
    controls_.SetSensitivity(settings.sensitivity);
}

Result<int64_t> CaptureStream::CaptureStill(const RequestSettings& settings, Size size,
                                            I420Image* image, std::vector<uint8_t>* jpeg) {
    Stop();
    format_.reset();
    if (pipeline_ == nullptr) return Error(EINVAL) << "no still capture without a pipeline";

    if (auto arriving = pipeline_->Configure(V4L2_PIX_FMT_JPEG, size); !arriving.ok()) {
        return arriving.error();
    }
    const auto format = device_->SetFormat(V4L2_PIX_FMT_JPEG, static_cast<uint32_t>(size.width),
                                           static_cast<uint32_t>(size.height));
    if (!format.ok()) return format.error();
    ApplyControls(settings);

    const auto stop = ::android::base::make_scope_guard([this] { Stop(); });
    if (auto started = device_->StartStreaming(1); !started.ok()) return started.error();
    const auto frame = device_->DequeueFrame(kStillTimeout);
    if (!frame.ok()) return frame.error();
    if (frame->error || frame->planes.empty() || !ConvertToI420(*format, *frame, image)) {
        return Error(EIO) << device_->Info().name << ": unusable still";
    }
    const auto& plane = frame->planes[0];
    jpeg->assign(plane.data, plane.data + plane.bytes_used);
    frame_size_ = size;
    LOG(INFO) << device_->Info().name << ": still " << size.width << "x" << size.height << ", "
              << jpeg->size() << " bytes";
    return BoottimeTimestamp(*frame);
}

Result<int64_t> CaptureStream::Capture(I420Image* image, int64_t not_before_ns, bool keep) {
    if (!format_.has_value() || !device_->IsStreaming()) {
        return Error(EINVAL) << device_->Info().name << ": not streaming";
    }
    ReleaseKept();
    const auto timeout = std::max(
            kMinFrameTimeout, std::chrono::milliseconds(3 * interval_.ToNanoseconds() / 1'000'000));

    int stale = 0;
    for (int attempt = 0; attempt <= kMaxSkippedFrames; ++attempt) {
        auto frame = device_->DequeueFrame(timeout);
        if (!frame.ok()) return frame.error();

        if (frame->timestamp_ns > 0 && frame->timestamp_ns < not_before_ns &&
            stale++ < kMaxStaleFrames) {
            if (auto queued = device_->QueueFrame(frame->index); !queued.ok()) {
                if (queued.error().code().value() == ENODEV) return queued.error();
                LOG(WARNING) << queued.error().message();
            }
            --attempt;
            continue;
        }

        const bool kept = keep && Keep(*frame);
        const bool converted = kept   ? true
                               : raw_ ? isp_.Process(*format_, *frame, isp_3a_.params(), image)
                                      : ConvertToI420(*format_, *frame, image);
        if (raw_ && converted) isp_3a_.Update(isp_.stats());
        const int64_t timestamp = BoottimeTimestamp(*frame);

        if (kept) {
            focus_.Update();
            return timestamp;
        }
        if (auto queued = device_->QueueFrame(frame->index); !queued.ok()) {
            if (queued.error().code().value() == ENODEV) return queued.error();
            LOG(WARNING) << queued.error().message();
        }
        if (converted) {
            focus_.Update();
            return timestamp;
        }
    }
    return Error(EIO) << device_->Info().name << ": no usable frame";
}

bool CaptureStream::Keep(const CapturedFrame& frame) {
    if (raw_ || format_->fourcc != V4L2_PIX_FMT_YUV420 || format_->planes.size() != 1 ||
        frame.planes.size() != 1 || frame.error) {
        return false;
    }
    DmabufImage image;
    image.width = format_->width;
    image.height = format_->height;
    image.y_stride = format_->planes[0].bytes_per_line;
    if (image.y_stride == 0) image.y_stride = image.width;
    image.c_stride = (image.y_stride + 1) / 2;
    const uint32_t chroma_size = image.c_stride * ((image.height + 1) / 2);
    image.cb_offset = image.y_stride * image.height;
    image.cr_offset = image.cb_offset + chroma_size;
    if (frame.planes[0].bytes_used < image.cr_offset + chroma_size) return false;

    if (exported_.size() <= frame.index) exported_.resize(frame.index + 1);
    auto& fd = exported_[frame.index];
    if (fd.get() < 0) {
        auto exported = device_->ExportBuffer(frame.index, 0);
        if (!exported.ok()) {
            LOG(DEBUG) << exported.error().message();
            return false;
        }
        fd = std::move(*exported);
    }
    image.fd = fd.get();
    kept_ = image;
    kept_frame_ = frame;
    kept_converted_ = false;
    return true;
}

bool CaptureStream::ConvertKept(I420Image* image) {
    if (kept_.has_value() && !kept_converted_) {
        kept_converted_ = ConvertToI420(*format_, kept_frame_, image);
        return kept_converted_;
    }
    return true;
}

void CaptureStream::ReleaseKept() {
    if (!kept_.has_value()) return;
    kept_.reset();
    if (auto queued = device_->QueueFrame(kept_frame_.index); !queued.ok()) {
        LOG(WARNING) << queued.error().message();
    }
}

void CaptureStream::Stop() {
    kept_.reset();
    exported_.clear();
    device_->StopStreaming();
}

}  // namespace aidl::android::hardware::camera::mainline
