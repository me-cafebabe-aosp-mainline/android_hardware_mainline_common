/*
 * SPDX-FileCopyrightText: The LineageOS Project
 * SPDX-License-Identifier: Apache-2.0
 */

#define LOG_TAG "MainlineCamera_Gralloc"

#include <aidl/android/hardware/graphics/common/BufferUsage.h>
#include <aidl/android/hardware/graphics/common/PlaneLayoutComponentType.h>
#include <android-base/logging.h>
#include <ui/GraphicBufferMapper.h>
#include <ui/Rect.h>

#include "session/GraphicBuffers.h"

namespace aidl::android::hardware::camera::mainline {

namespace {

using ::aidl::android::hardware::graphics::common::BufferUsage;
using ::aidl::android::hardware::graphics::common::PlaneLayoutComponentType;
using ::android::GraphicBufferMapper;

constexpr uint32_t kWriteUsage = static_cast<uint32_t>(BufferUsage::CPU_WRITE_OFTEN);

// A native_handle_t borrowing the file descriptors of `handle`; free it with
// native_handle_delete(), not native_handle_close().
native_handle_t* MakeFromAidl(const ::aidl::android::hardware::common::NativeHandle& handle) {
    native_handle_t* raw = native_handle_create(static_cast<int>(handle.fds.size()),
                                                static_cast<int>(handle.ints.size()));
    if (raw == nullptr) return nullptr;
    for (size_t i = 0; i < handle.fds.size(); ++i) raw->data[i] = handle.fds[i].get();
    for (size_t i = 0; i < handle.ints.size(); ++i) {
        raw->data[handle.fds.size() + i] = handle.ints[i];
    }
    return raw;
}

class GrallocBuffers : public GraphicBuffers {
  public:
    buffer_handle_t Import(const ::aidl::android::hardware::common::NativeHandle& handle) override {
        // Borrows the file descriptors of `handle`; importing clones them.
        native_handle_t* raw = MakeFromAidl(handle);
        if (raw == nullptr) return nullptr;
        buffer_handle_t imported = nullptr;
        const auto status = GraphicBufferMapper::get().importBufferNoValidate(raw, &imported);
        native_handle_delete(raw);
        if (status != ::android::OK) {
            LOG(ERROR) << "failed to import a buffer: " << status;
            return nullptr;
        }
        return imported;
    }

    void Free(buffer_handle_t buffer) override { GraphicBufferMapper::get().freeBuffer(buffer); }

    std::optional<YuvDestination> LockYuv(buffer_handle_t buffer, Size size) override {
        android_ycbcr ycbcr = {};
        const auto status = GraphicBufferMapper::get().lockYCbCr(
                buffer, kWriteUsage, ::android::Rect(size.width, size.height), &ycbcr);
        if (status != ::android::OK) {
            LOG(ERROR) << "failed to lock a YUV buffer: " << status;
            return std::nullopt;
        }
        return YuvDestination{
                .y = static_cast<uint8_t*>(ycbcr.y),
                .cb = static_cast<uint8_t*>(ycbcr.cb),
                .cr = static_cast<uint8_t*>(ycbcr.cr),
                .y_stride = static_cast<int32_t>(ycbcr.ystride),
                .c_stride = static_cast<int32_t>(ycbcr.cstride),
                .c_step = static_cast<int32_t>(ycbcr.chroma_step),
        };
    }

    std::optional<RgbaDestination> Lock(buffer_handle_t buffer, Size size) override {
        void* address = nullptr;
        const auto status = GraphicBufferMapper::get().lock(
                buffer, kWriteUsage, ::android::Rect(size.width, size.height), &address);
        if (status != ::android::OK || address == nullptr) {
            LOG(ERROR) << "failed to lock a buffer: " << status;
            return std::nullopt;
        }
        int32_t stride = size.width * 4;
        std::vector<::android::ui::PlaneLayout> layouts;
        if (GraphicBufferMapper::get().getPlaneLayouts(buffer, &layouts) == ::android::OK &&
            !layouts.empty() && layouts[0].strideInBytes > 0) {
            stride = static_cast<int32_t>(layouts[0].strideInBytes);
        }
        return RgbaDestination{.data = static_cast<uint8_t*>(address), .stride_bytes = stride};
    }

    void Unlock(buffer_handle_t buffer) override {
        if (GraphicBufferMapper::get().unlock(buffer) != ::android::OK) {
            LOG(WARNING) << "failed to unlock a buffer";
        }
    }

    std::optional<DmabufImage> DescribeYuv(buffer_handle_t buffer, Size size) override {
        std::vector<::android::ui::PlaneLayout> layouts;
        if (buffer->numFds < 1 ||
            GraphicBufferMapper::get().getPlaneLayouts(buffer, &layouts) != ::android::OK ||
            (layouts.size() != 2 && layouts.size() != 3) || layouts[0].offsetInBytes != 0 ||
            layouts[1].strideInBytes != layouts.back().strideInBytes) {
            return std::nullopt;
        }
        const int64_t luma_size = layouts[0].strideInBytes * size.height;
        if (layouts[1].offsetInBytes < luma_size || layouts.back().offsetInBytes < luma_size) {
            return std::nullopt;
        }
        const bool semi_planar = layouts.size() == 2;
        const std::vector<std::vector<PlaneLayoutComponentType>> planes =
                semi_planar ? std::vector<std::vector<
                                      PlaneLayoutComponentType>>{{PlaneLayoutComponentType::Y},
                                                                 {PlaneLayoutComponentType::CB,
                                                                  PlaneLayoutComponentType::CR}}
                            : std::vector<std::vector<PlaneLayoutComponentType>>{
                                      {PlaneLayoutComponentType::Y},
                                      {PlaneLayoutComponentType::CB},
                                      {PlaneLayoutComponentType::CR}};
        for (size_t plane = 0; plane < layouts.size(); ++plane) {
            const auto& components = layouts[plane].components;
            if (components.size() != planes[plane].size()) return std::nullopt;
            for (size_t i = 0; i < components.size(); ++i) {
                if (components[i].type.value != static_cast<int64_t>(planes[plane][i]) ||
                    components[i].offsetInBits != static_cast<int64_t>(i * 8)) {
                    return std::nullopt;
                }
            }
        }
        return DmabufImage{.fd = buffer->data[0],
                           .width = static_cast<uint32_t>(size.width),
                           .height = static_cast<uint32_t>(size.height),
                           .y_stride = static_cast<uint32_t>(layouts[0].strideInBytes),
                           .c_stride = static_cast<uint32_t>(layouts[1].strideInBytes),
                           .cb_offset = static_cast<uint32_t>(layouts[1].offsetInBytes),
                           .cr_offset = static_cast<uint32_t>(layouts.back().offsetInBytes +
                                                              (semi_planar ? 1 : 0)),
                           .c_step = semi_planar ? 2u : 1u};
    }
};

}  // namespace

std::shared_ptr<GraphicBuffers> CreateGrallocBuffers() {
    return std::make_shared<GrallocBuffers>();
}

}  // namespace aidl::android::hardware::camera::mainline
