// SPDX-License-Identifier: GPL-2.0-or-later
// orinvnc: screen capture. Mirrors the main display's layer stack into a virtual display (as
// frameworks/av/cmds/screenrecord does) whose buffers land in a CpuConsumer. Full device control uses a SECURE
// virtual display, so FLAG_SECURE windows are captured too (only uid root/graphics/system may create one,
// SurfaceFlinger::createVirtualDisplay); limited mode a normal one, where secure layers show black.
#pragma once

#include <algorithm>
#include <atomic>
#include <chrono>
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

// Not a RefBase itself: the BufferQueue promotes its listener to sp<> and frees it at the last decStrong, so the
// listener is a separate heap object (a static Capture as listener aborted in free(), boot 63 tombstone_24).
class Capture {
  public:
    // Reads the main display's current geometry. Returns false if no physical display is found.
    static bool queryGeometry(DisplayGeometry* out);

    // Starts mirroring at width x height (the VNC framebuffer size, already scaled). secure: capture FLAG_SECURE
    // layers too (full device control). SurfaceFlinger is asked for no rate cap: a capped virtual display is left
    // out on off-phase vsyncs and misses layer-stack rebuilds, so it can keep an empty layer list and never
    // compose again (frozen picture, 2026-12-17). The caller paces the capture instead (update()).
    bool start(const DisplayGeometry& geometry, uint32_t width, uint32_t height, bool secure);
    void stop();
    bool running() const { return mDisplayToken != nullptr; }
    bool secure() const { return mSecure; }

    // SurfaceFlinger composes the virtual display only when content changes, and its first frame after start is
    // none at all (boot 63: picture appeared only after a swipe). Forces compositions via a tiny layer change.
    void kick(bool phase);

    // Frame gate. Uncapped, SurfaceFlinger composed the virtual display (by GPU) on every frame it composed, ~40/s
    // under a game, and each composite waited for it: the game got its buffers back late and lost ~25% of its
    // frame rate (traces 2026-12-17). So the mirror is shown only while a frame is wanted: requestFrame() shows it
    // (a geometry change, handled on the next vsync because nothing is capped, so no frozen picture), and the
    // first frame queued hides it again, before drain() waits for that frame's fence; that frame is the one kept.
    // Hiding costs SurfaceFlinger one composition of the now-empty
    // display; then it skips the display (empty and was empty) until the next requestFrame(). Frames that arrive
    // while hidden (that empty one, a late real one) are discarded; the gate reopens only kMinClosed after
    // closing, by when they are through. Returns true if it opened the gate.
    bool requestFrame();

    // Takes every queued frame off the BufferQueue. A frame queued while the gate is open closes it and is kept,
    // locked, until update(); the others are released unused. Call it every main-loop tick, before
    // requestFrame(), so SurfaceFlinger never waits for a free buffer.
    void drain();

    // If a frame is held (drain() runs first): copies it into fb (width*4 bytes per row, RGBX), calls
    // dirty(x1, y1, x2, y2) for each 32x32 tile that changed and releases it. Returns true if a frame was used.
    // The caller paces this to the capture rate; a frame held in between is replaced by newer ones, never lost.
    template <typename DirtyFn>
    bool update(uint8_t* fb, DirtyFn dirty);

  private:
    struct FrameListener : public android::ConsumerBase::FrameAvailableListener {
        std::atomic<bool> available{false};
        void onFrameAvailable(const android::BufferItem&) override { available = true; }
    };

    void releaseHeld();
    void closeGate();
    static bool isEmptyFrame(const android::CpuConsumer::LockedBuffer& buf);

    static constexpr std::chrono::milliseconds kMinClosed{34};  // 4 vsyncs at 120 Hz

    android::sp<FrameListener> mListener;
    android::sp<android::CpuConsumer> mConsumer;
    android::sp<android::IBinder> mDisplayToken;
    android::sp<android::SurfaceControl> mMirrorRoot;
    android::sp<android::SurfaceControl> mNudge;
    uint32_t mWidth = 0;
    uint32_t mHeight = 0;
    uint32_t mLogicalWidth = 0;
    uint32_t mLogicalHeight = 0;
    bool mFirstFrame = true;
    bool mSecure = false;
    android::CpuConsumer::LockedBuffer mHeld;  // newest frame, locked (maxLockedBuffers 2: one held, one to swap in)
    bool mHasHeld = false;
    bool mGateOpen = true;  // start() shows the mirror: the first frame comes without a request
    bool mWantFrame = false;  // gate closed on a queued frame that drain() has not locked yet
    std::chrono::steady_clock::time_point mClosedAt;
    uint64_t mFrames = 0;     // taken while the gate was open (this capture)
    uint64_t mDiscarded = 0;  // released unused while it was closed
    uint64_t mEmpty = 0;      // empty compositions (a late hide) dropped in place of a frame
};

template <typename DirtyFn>
bool Capture::update(uint8_t* fb, DirtyFn dirty) {
    drain();
    if (!mHasHeld) return false;
    const android::CpuConsumer::LockedBuffer& buf = mHeld;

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
    releaseHeld();
    return true;
}

}  // namespace orinvnc
