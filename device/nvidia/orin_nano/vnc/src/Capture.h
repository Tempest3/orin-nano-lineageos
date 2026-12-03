// SPDX-License-Identifier: GPL-2.0-or-later
// orinvnc: screen capture. Mirrors the main display's layer stack into a SECURE virtual display (as
// frameworks/av/cmds/screenrecord does) whose buffers land in a CpuConsumer, so FLAG_SECURE windows are captured
// too. Only uid root/graphics/system may create a secure display (SurfaceFlinger::createVirtualDisplay).
#pragma once

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <cstring>

#include <gui/CpuConsumer.h>
#include <gui/SurfaceComposerClient.h>
#include <ui/DisplayState.h>
#include <ui/Rotation.h>
#include <utils/RefBase.h>

namespace orinvnc {

struct DisplayGeometry {
    uint32_t naturalWidth = 0;   // panel coordinates (what the touchscreen reports)
    uint32_t naturalHeight = 0;
    uint32_t logicalWidth = 0;   // layer stack space (rotated as the user sees it)
    uint32_t logicalHeight = 0;
    android::ui::Rotation orientation = android::ui::ROTATION_0;
    bool operator==(const DisplayGeometry& o) const {
        return naturalWidth == o.naturalWidth && naturalHeight == o.naturalHeight &&
               logicalWidth == o.logicalWidth && logicalHeight == o.logicalHeight &&
               orientation == o.orientation;
    }
    bool operator!=(const DisplayGeometry& o) const { return !(*this == o); }
};

class Capture : public android::ConsumerBase::FrameAvailableListener {
  public:
    // Reads the main display's current geometry. Returns false if no physical display is found.
    static bool queryGeometry(DisplayGeometry* out);

    // Starts mirroring at width x height (the VNC framebuffer size, already scaled). maxFps caps SurfaceFlinger's
    // rendering of the virtual display.
    bool start(const DisplayGeometry& geometry, uint32_t width, uint32_t height, float maxFps);
    void stop();
    bool running() const { return mDisplayToken != nullptr; }

    // If a new frame arrived: copies the newest one into fb (width*4 bytes per row, RGBX) and calls
    // dirty(x1, y1, x2, y2) for each 32x32 tile that changed. Returns true if a frame was consumed.
    template <typename DirtyFn>
    bool update(uint8_t* fb, DirtyFn dirty);

    void onFrameAvailable(const android::BufferItem& item) override;

  private:
    bool lockNewest(android::CpuConsumer::LockedBuffer* out);

    android::sp<android::CpuConsumer> mConsumer;
    android::sp<android::IBinder> mDisplayToken;
    android::sp<android::SurfaceControl> mMirrorRoot;
    uint32_t mWidth = 0;
    uint32_t mHeight = 0;
    std::atomic<bool> mFrameAvailable{false};
    bool mFirstFrame = true;
};

template <typename DirtyFn>
bool Capture::update(uint8_t* fb, DirtyFn dirty) {
    if (!mConsumer || !mFrameAvailable.exchange(false)) return false;
    android::CpuConsumer::LockedBuffer buf;
    if (!lockNewest(&buf)) return false;

    constexpr uint32_t kTile = 32;
    const uint32_t w = std::min(mWidth, buf.width);
    const uint32_t h = std::min(mHeight, buf.height);
    const size_t fbStride = static_cast<size_t>(mWidth) * 4;
    const size_t srcStride = static_cast<size_t>(buf.stride) * 4;
    for (uint32_t ty = 0; ty < h; ty += kTile) {
        const uint32_t th = std::min(kTile, h - ty);
        for (uint32_t tx = 0; tx < w; tx += kTile) {
            const uint32_t tw = std::min(kTile, w - tx);
            const size_t rowBytes = static_cast<size_t>(tw) * 4;
            bool changed = mFirstFrame;
            for (uint32_t y = ty; y < ty + th && !changed; ++y) {
                changed = memcmp(fb + y * fbStride + tx * 4, buf.data + y * srcStride + tx * 4, rowBytes) != 0;
            }
            if (!changed) continue;
            for (uint32_t y = ty; y < ty + th; ++y) {
                memcpy(fb + y * fbStride + tx * 4, buf.data + y * srcStride + tx * 4, rowBytes);
            }
            dirty(tx, ty, tx + tw, ty + th);
        }
    }
    mFirstFrame = false;
    mConsumer->unlockBuffer(buf);
    return true;
}

}  // namespace orinvnc
