// SPDX-License-Identifier: GPL-2.0-or-later
#define LOG_TAG "orinvnc"

#include "Capture.h"

#include <chrono>
#include <cstdlib>
#include <random>

#include <android/gui/ISurfaceComposerClient.h>
#include <log/log.h>
#include <ui/DisplayMode.h>
#include <ui/PixelFormat.h>

using android::BufferItem;
using android::CpuConsumer;
using android::IBinder;
using android::NO_ERROR;
using android::PhysicalDisplayId;
using android::Rect;
using android::sp;
using android::SurfaceComposerClient;

namespace orinvnc {

static sp<IBinder> mainDisplay(PhysicalDisplayId* idOut) {
    const auto ids = SurfaceComposerClient::getPhysicalDisplayIds();
    if (ids.empty()) return nullptr;
    if (idOut) *idOut = ids.front();
    return SurfaceComposerClient::getPhysicalDisplayToken(ids.front());
}

bool Capture::queryGeometry(DisplayGeometry* out) {
    sp<IBinder> token = mainDisplay(nullptr);
    if (token == nullptr) return false;
    android::ui::DisplayState state;
    android::ui::DisplayMode mode;
    if (SurfaceComposerClient::getDisplayState(token, &state) != NO_ERROR ||
        SurfaceComposerClient::getActiveDisplayMode(token, &mode) != NO_ERROR) {
        return false;
    }
    out->naturalWidth = static_cast<uint32_t>(mode.resolution.getWidth());
    out->naturalHeight = static_cast<uint32_t>(mode.resolution.getHeight());
    out->logicalWidth = static_cast<uint32_t>(state.layerStackSpaceRect.getWidth());
    out->logicalHeight = static_cast<uint32_t>(state.layerStackSpaceRect.getHeight());
    out->orientation = state.orientation;
    return out->naturalWidth > 0 && out->logicalWidth > 0;
}

bool Capture::start(const DisplayGeometry& geometry, uint32_t width, uint32_t height, bool secure) {
    stop();
    PhysicalDisplayId displayId;
    if (mainDisplay(&displayId) == nullptr) {
        ALOGE("capture: no physical display");
        return false;
    }

    auto [consumer, surface] = CpuConsumer::create(/*maxLockedBuffers=*/2);
    consumer->setName(android::String8("orinvnc"));
    consumer->setDefaultBufferSize(width, height);
    consumer->setDefaultBufferFormat(android::PIXEL_FORMAT_RGBA_8888);
    mListener = android::sp<FrameListener>::make();
    consumer->setFrameAvailableListener(mListener);

    // Secure (full device control): FLAG_SECURE content (lock screen, permission dialogs) is rendered instead of
    // blacked out. Limited mode: not secure.
    sp<IBinder> dpy = SurfaceComposerClient::createVirtualDisplay("orinvnc", /*isSecure=*/secure,
                                                                  // true gave ~15 fps at a 30 cap (boot 63)
                                                                  /*optimizeForPower=*/false,
                                                                  /*uniqueId=*/"", android::gui::Uid::INVALID.val(),
                                                                  // 0 = no SurfaceFlinger rate cap (Capture.h)
                                                                  /*requestedRefreshRate=*/0.0f);
    if (dpy == nullptr) {
        ALOGE("capture: createVirtualDisplay failed (uid must be root/graphics/system)");
        return false;
    }

    // A fresh random layer stack for our display; the mirror of the main display is placed on it.
    std::mt19937 rng(static_cast<uint32_t>(std::chrono::steady_clock::now().time_since_epoch().count()));
    const auto layerStack = android::ui::LayerStack::fromValue(rng() | 0x40000000u);

    SurfaceComposerClient::Transaction t;
    t.setDisplaySurface(dpy, surface);
    t.setDisplayProjection(dpy, android::ui::ROTATION_0,
                           Rect(static_cast<int32_t>(geometry.logicalWidth), static_cast<int32_t>(geometry.logicalHeight)),
                           Rect(static_cast<int32_t>(width), static_cast<int32_t>(height)));
    t.setDisplayLayerStack(dpy, layerStack);
    sp<android::SurfaceControl> mirror = SurfaceComposerClient::getDefault()->mirrorLayerStack(displayId);
    if (mirror == nullptr) {
        ALOGE("capture: mirrorLayerStack failed");
        SurfaceComposerClient::destroyVirtualDisplay(dpy);
        return false;
    }
    t.setLayerStack(mirror, layerStack);
    sp<android::SurfaceControl> nudge = SurfaceComposerClient::getDefault()->createSurface(
            android::String8("orinvnc-nudge"), 1, 1, android::PIXEL_FORMAT_RGBA_8888,
            android::gui::ISurfaceComposerClient::eFXSurfaceEffect);
    if (nudge != nullptr) {
        t.setLayerStack(nudge, layerStack);
        t.setLayer(nudge, 0x7fffffff);
        t.setCrop(nudge, Rect(1, 1));
        t.setColor(nudge, android::half3(0, 0, 0));
        t.setAlpha(nudge, 0.004f);
        t.show(nudge);
    } else {
        ALOGW("capture: no nudge layer; the first picture waits for a screen change");
    }
    t.apply();
    mNudge = nudge;

    mConsumer = consumer;
    mDisplayToken = dpy;
    mMirrorRoot = mirror;
    mWidth = width;
    mHeight = height;
    mLogicalWidth = geometry.logicalWidth;
    mLogicalHeight = geometry.logicalHeight;
    mFirstFrame = true;
    mSecure = secure;
    mHasHeld = false;
    mGateOpen = true;
    mWantFrame = false;
    mFrames = mDiscarded = mEmpty = 0;
    ALOGI("capture: %ux%u from %ux%u (rotation %d), %s", width, height, geometry.logicalWidth,
          geometry.logicalHeight, static_cast<int>(geometry.orientation),
          secure ? "secure" : "not secure (limited mode)");
    return true;
}

// A changed projection marks the whole display dirty. shrink=true nudges it by 2 rows, false restores it (that
// frame is the one that stays). main calls them in separate loop rounds so SurfaceFlinger composes both.
// A projection change did not make SurfaceFlinger compose (boot 63: 0 frames until a swipe). A layer change does:
// a 1x1 effect layer on our own layer stack (only in the VNC picture, never on the real display) whose alpha
// alternates between two practically invisible values.
void Capture::kick(bool phase) {
    if (mNudge == nullptr) return;
    SurfaceComposerClient::Transaction t;
    t.setAlpha(mNudge, phase ? 0.008f : 0.004f);  // created at 0.004: phase 1 changes it, phase 2 restores
    t.apply();
}

void Capture::stop() {
    if (mDisplayToken != nullptr) {
        SurfaceComposerClient::destroyVirtualDisplay(mDisplayToken);
        mDisplayToken.clear();
        ALOGI("capture: stopped (%llu frames taken, %llu discarded while hidden, %llu empty dropped)",
              static_cast<unsigned long long>(mFrames), static_cast<unsigned long long>(mDiscarded),
              static_cast<unsigned long long>(mEmpty));
    }
    mMirrorRoot.clear();
    mNudge.clear();
    if (mConsumer != nullptr) {
        releaseHeld();
        mConsumer->abandon();
        mConsumer.clear();
    }
    mListener.clear();
}

// Locks each queued frame. A frame queued while the gate is open closes it at once, before any lock, and the first
// frame locked after that is kept (Capture.h); the rest are released unused. Needs maxLockedBuffers >= 2: the
// held frame stays locked while the next one is locked.
// Closing before the lock matters where the acquire fence is still pending when the buffer is queued (Pi 5: v3d,
// the GPU composition finishes 20-35 ms later under a game): the gate used to close only after up to kMaxDrain
// such waits, so SurfaceFlinger composed the mirror on 5-6 vsyncs per frame used, ~6 frames/s, uneven
// (atrace 2026-12-18).
// At most kMaxDrain buffers per call: a new frame can arrive during every fence wait, and an unbounded loop never
// returns. The main loop then starves: no new clients, no capture stop on disconnect (Pi 5, 2026-12-17).
// Leftovers set `available` again, so the next main-loop round continues.
void Capture::drain() {
    if (!mConsumer || !mListener->available.exchange(false)) return;
    if (mGateOpen) {
        closeGate();
        mWantFrame = true;
    }
    constexpr int kMaxDrain = 4;
    CpuConsumer::LockedBuffer next;
    int taken = 0;
    while (taken < kMaxDrain && mConsumer->lockNextBuffer(&next) == NO_ERROR) {
        ++taken;
        if (!mWantFrame) {
            mConsumer->unlockBuffer(next);
            ++mDiscarded;
            continue;
        }
        // The empty composition after a hide, arriving late (hide latched a vsync late, or SurfaceFlinger
        // behind): queued after the next requestFrame(), it was taken as the answer and sent as a black frame
        // every 20-40 s (Pi 5, 2026-12-18). Drop it; the main loop asks again after kMinClosed.
        if (isEmptyFrame(next)) {
            mConsumer->unlockBuffer(next);
            mWantFrame = false;
            if (++mEmpty <= 5 || mEmpty % 100 == 0) {
                ALOGI("capture: empty frame dropped (%llu so far)", static_cast<unsigned long long>(mEmpty));
            }
            continue;
        }
        ++mFrames;
        releaseHeld();
        mHeld = next;
        mHasHeld = true;
        mWantFrame = false;
    }
    if (taken == kMaxDrain) mListener->available.store(true);
}

// SurfaceFlinger composes an empty display by clearing it to transparent (SkiaRenderEngine drawLayers:
// SK_ColorTRANSPARENT) and drawing nothing; a mirrored screen is covered by opaque layers. So: alpha 0 at all of a
// 4x4 grid of sample points = the empty frame. Buffers are RGBA_8888 (alpha = byte 3).
bool Capture::isEmptyFrame(const CpuConsumer::LockedBuffer& buf) {
    if (buf.format != android::PIXEL_FORMAT_RGBA_8888 || buf.data == nullptr || buf.width == 0 || buf.height == 0) {
        return false;
    }
    for (uint32_t gy = 0; gy < 4; ++gy) {
        const uint32_t y = (2 * gy + 1) * buf.height / 8;
        for (uint32_t gx = 0; gx < 4; ++gx) {
            const uint32_t x = (2 * gx + 1) * buf.width / 8;
            if (buf.data[(static_cast<size_t>(y) * buf.stride + x) * 4 + 3] != 0) return false;
        }
    }
    return true;
}

bool Capture::requestFrame() {
    if (mDisplayToken == nullptr || mGateOpen) return false;
    if (std::chrono::steady_clock::now() - mClosedAt < kMinClosed) return false;
    SurfaceComposerClient::Transaction t;
    t.show(mMirrorRoot);
    if (mNudge != nullptr) t.show(mNudge);
    t.apply();
    mGateOpen = true;
    return true;
}

void Capture::closeGate() {
    SurfaceComposerClient::Transaction t;
    t.hide(mMirrorRoot);
    if (mNudge != nullptr) t.hide(mNudge);
    t.apply();
    mGateOpen = false;
    mClosedAt = std::chrono::steady_clock::now();
}

void Capture::releaseHeld() {
    if (!mHasHeld) return;
    mConsumer->unlockBuffer(mHeld);
    mHasHeld = false;
}

}  // namespace orinvnc
