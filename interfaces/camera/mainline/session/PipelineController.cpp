/*
 * SPDX-FileCopyrightText: The LineageOS Project
 * SPDX-License-Identifier: Apache-2.0
 */

#define LOG_TAG "MainlineCamera_Pipeline"

#include "session/PipelineController.h"

#include <linux/media.h>
#include <linux/videodev2.h>

#include <algorithm>
#include <cerrno>

#include <android-base/logging.h>

namespace aidl::android::hardware::camera::mainline {

namespace {

using ::android::base::Error;
using ::android::base::Result;

bool IsEnabled(const MediaTopology::Link& link) {
    return (link.flags & MEDIA_LNK_FL_ENABLED) != 0;
}

bool IsImmutable(const MediaTopology::Link& link) {
    return (link.flags & MEDIA_LNK_FL_IMMUTABLE) != 0;
}

}  // namespace

Result<std::unique_ptr<PipelineController>> PipelineController::Open(
        std::shared_ptr<const MediaPipeline> pipeline, const DeviceOpeners& open) {
    auto media = open.media(pipeline->media_path);
    if (!media.ok()) return media.error();
    auto sensor = open.subdev(pipeline->sensor_subdev);
    if (!sensor.ok()) return sensor.error();
    std::unique_ptr<PipelineController> controller(new PipelineController(
            std::move(pipeline), open, std::move(*media), std::move(*sensor)));
    if (auto result = controller->EnableLinks(); !result.ok()) return result.error();
    controller->controls_.Add(controller->sensor_.get());
    for (const auto& hop : controller->pipeline_->hops) {
        if (hop.sink_subdev.empty()) continue;
        auto stage = controller->Stage(hop.sink_subdev);
        if (!stage.ok()) return stage.error();
        controller->controls_.Add(*stage);
    }
    return controller;
}

PipelineController::PipelineController(std::shared_ptr<const MediaPipeline> pipeline,
                                       DeviceOpeners open, std::unique_ptr<MediaDevice> media,
                                       std::unique_ptr<SubDevice> sensor)
    : pipeline_(std::move(pipeline)),
      open_(std::move(open)),
      media_(std::move(media)),
      sensor_(std::move(sensor)) {}

Result<SubDevice*> PipelineController::Stage(const std::string& path) {
    auto it = stages_.find(path);
    if (it == stages_.end()) {
        auto stage = open_.subdev(path);
        if (!stage.ok()) return stage.error();
        it = stages_.emplace(path, std::move(*stage)).first;
    }
    return it->second.get();
}

Result<void> PipelineController::EnableLinks() {
    // The current state of the links, which other cameras of the same media
    // device may have changed.
    const MediaTopology& topology = media_->Topology();
    for (const auto& hop : pipeline_->hops) {
        const MediaTopology::Link* link = nullptr;
        for (const auto& candidate : topology.links) {
            if (candidate.id == hop.link.id) link = &candidate;
        }
        if (link == nullptr) return Error(ENODEV) << "link " << hop.link.id << " is gone";

        // A sink pad takes one stream: disable whatever else feeds it.
        for (const auto& other : topology.links) {
            if (other.id == link->id || other.sink != link->sink || !IsEnabled(other) ||
                IsImmutable(other)) {
                continue;
            }
            if (auto result = media_->SetupLink(other, false); !result.ok()) return result;
        }
        if (!IsEnabled(*link) && !IsImmutable(*link)) {
            if (auto result = media_->SetupLink(*link, true); !result.ok()) return result;
        }
    }
    return {};
}

Result<Size> PipelineController::Configure(uint32_t fourcc, Size size) {
    const MediaPipeline::Format* format = pipeline_->FindFormat(fourcc);
    if (format == nullptr) return Error(EINVAL) << "the pipeline does not deliver this format";

    // Reopen the media device so that its topology is current.
    auto media = open_.media(pipeline_->media_path);
    if (!media.ok()) return media.error();
    media_ = std::move(*media);
    if (auto result = EnableLinks(); !result.ok()) return result.error();

    const uint32_t width = static_cast<uint32_t>(size.width);
    const uint32_t height = static_cast<uint32_t>(size.height);
    const bool scaled =
            std::any_of(format->scaled_sizes.begin(), format->scaled_sizes.end(),
                        [&](const auto& s) { return s.width == width && s.height == height; });

    auto current = sensor_->SetFormat(
            pipeline_->sensor_pad, {format->sensor_code, scaled ? format->full_size.width : width,
                                    scaled ? format->full_size.height : height});
    if (!current.ok()) return current.error();
    MbusFormat stream = *current;
    LOG(DEBUG) << pipeline_->sensor_entity << ": 0x" << std::hex << stream.code << std::dec << " "
               << stream.width << "x" << stream.height;

    // Every stage takes what the previous one sends and passes it on,
    // converted where it is a converting stage.
    for (const auto& hop : pipeline_->hops) {
        if (hop.sink_subdev.empty()) break;  // The video node.
        auto stage = Stage(hop.sink_subdev);
        if (!stage.ok()) return stage.error();
        auto sink = (*stage)->SetFormat(hop.sink_pad, stream);
        if (!sink.ok()) return sink.error();

        const uint32_t code =
                hop.converter && format->output_code != 0 ? format->output_code : sink->code;
        uint32_t out_width = sink->width;
        uint32_t out_height = sink->height;
        if (hop.scaler) {
            const auto scale_to = [&](uint32_t to_width, uint32_t to_height) -> Result<void> {
                auto composed = (*stage)->SetSelection(hop.sink_pad, V4L2_SEL_TGT_COMPOSE, to_width,
                                                       to_height);
                if (!composed.ok()) return composed;
                return (*stage)->SetSelection(hop.source_pad, V4L2_SEL_TGT_CROP, to_width,
                                              to_height);
            };
            auto result = scale_to(scaled ? width : out_width, scaled ? height : out_height);
            if (result.ok() && scaled) {
                out_width = width;
                out_height = height;
            } else if (!result.ok()) {
                LOG(WARNING) << hop.sink_entity << ": not scaling: " << result.error().message();
                if (scaled) (void)scale_to(out_width, out_height);
            }
        }
        auto source = (*stage)->SetFormat(hop.source_pad, {code, out_width, out_height});
        if (!source.ok()) {
            // Some stages derive their source format from the sink.
            LOG(DEBUG) << source.error().message();
            source = (*stage)->GetFormat(hop.source_pad);
            if (!source.ok()) return source.error();
        }
        stream = *source;
        LOG(DEBUG) << hop.sink_entity << ": 0x" << std::hex << stream.code << std::dec << " "
                   << stream.width << "x" << stream.height;
    }
    return Size{static_cast<int32_t>(stream.width), static_cast<int32_t>(stream.height)};
}

Result<Fraction> PipelineController::SetFrameInterval(const Fraction& interval) {
    return sensor_->SetFrameInterval(pipeline_->sensor_pad, interval);
}

}  // namespace aidl::android::hardware::camera::mainline
