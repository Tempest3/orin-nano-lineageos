// SPDX-License-Identifier: GPL-2.0-or-later
#define LOG_TAG "orinvnc"

#include "Capture.h"

#include <chrono>
#include <cstdlib>
#include <random>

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

bool Capture::start(const DisplayGeometry& geometry, uint32_t width, uint32_t height, float maxFps) {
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
    consumer->setFrameAvailableListener(this);

    // Secure: FLAG_SECURE content (lock screen, permission dialogs) is rendered instead of blacked out.
    sp<IBinder> dpy = SurfaceComposerClient::createVirtualDisplay("orinvnc", /*isSecure=*/true,
                                                                  /*optimizeForPower=*/true,
                                                                  /*uniqueId=*/"", android::gui::Uid::INVALID.val(),
                                                                  maxFps);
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
    t.apply();

    mConsumer = consumer;
    mDisplayToken = dpy;
    mMirrorRoot = mirror;
    mWidth = width;
    mHeight = height;
    mFirstFrame = true;
    ALOGI("capture: %ux%u from %ux%u (rotation %d), max %.0f fps, secure", width, height,
          geometry.logicalWidth, geometry.logicalHeight, static_cast<int>(geometry.orientation), maxFps);
    return true;
}

void Capture::stop() {
    if (mDisplayToken != nullptr) {
        SurfaceComposerClient::destroyVirtualDisplay(mDisplayToken);
        mDisplayToken.clear();
        ALOGI("capture: stopped");
    }
    mMirrorRoot.clear();
    if (mConsumer != nullptr) {
        mConsumer->abandon();
        mConsumer.clear();
    }
    mFrameAvailable = false;
}

void Capture::onFrameAvailable(const BufferItem& /*item*/) {
    mFrameAvailable = true;
}

// Locks the newest queued frame, dropping older ones (the client only ever needs the latest picture).
// Needs maxLockedBuffers >= 2: hold one frame while trying to lock a newer one.
bool Capture::lockNewest(CpuConsumer::LockedBuffer* out) {
    if (mConsumer->lockNextBuffer(out) != NO_ERROR) return false;
    CpuConsumer::LockedBuffer next;
    while (mConsumer->lockNextBuffer(&next) == NO_ERROR) {
        mConsumer->unlockBuffer(*out);
        *out = next;
    }
    return true;
}

}  // namespace orinvnc
