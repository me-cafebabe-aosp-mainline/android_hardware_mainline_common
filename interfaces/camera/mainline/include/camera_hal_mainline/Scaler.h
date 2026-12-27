/*
 * SPDX-FileCopyrightText: The LineageOS Project
 * SPDX-License-Identifier: Apache-2.0
 */

#pragma once

#include <cstdint>
#include <memory>

namespace aidl::android::hardware::camera::mainline {

// A YUV 4:2:0 image in one dma-buf, planar (`c_step` 1) or semi-planar
// (`c_step` 2). Y starts at offset 0. `fd` is borrowed
// for the call: a later one with the same number can be another buffer.
struct DmabufImage {
    int fd = -1;
    uint32_t width = 0;
    uint32_t height = 0;
    uint32_t y_stride = 0;
    uint32_t c_stride = 0;
    uint32_t cb_offset = 0;
    uint32_t cr_offset = 0;
    uint32_t c_step = 1;
};

struct ScalerCrop {
    uint32_t x = 0;
    uint32_t y = 0;
    uint32_t width = 0;
    uint32_t height = 0;
};

// Hardware crop, scale and copy from a capture buffer to an output buffer.
// Used by one thread at a time.
class Scaler {
  public:
    virtual ~Scaler() = default;

    // Scales `crop` of `source` to fill `destination`, and returns once it is
    // written. False if this conversion can not be done (the CPU does it then).
    virtual bool Scale(const DmabufImage& source, const ScalerCrop& crop,
                       const DmabufImage& destination) = 0;

    // Lets go of the hardware and of every buffer; Scale() takes them again.
    virtual void Release() = 0;
};

// Implemented by the library in the `scaler` Soong config variable. One per
// camera session.
std::shared_ptr<Scaler> CreateScaler();

}  // namespace aidl::android::hardware::camera::mainline
