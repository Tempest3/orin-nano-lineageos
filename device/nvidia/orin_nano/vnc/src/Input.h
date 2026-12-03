// SPDX-License-Identifier: GPL-2.0-or-later
// orinvnc: input. A uinput touchscreen + keyboard. Events are written as they arrive, so a press lasts exactly as
// long as the viewer holds it (droidVNC-NG's accessibility path doubled it; notes research.md 2026-12-03).
#pragma once

#include <cstdint>

// Android headers first: rfb.h pulls in zlib's zconf.h, which defines `far` empty and breaks math/mat4.h.
#include "Capture.h"

#include <rfb/rfb.h>

namespace orinvnc {

class Input {
  public:
    ~Input();
    // Creates the devices; the touchscreen reports panel (natural) coordinates.
    bool open(uint32_t naturalWidth, uint32_t naturalHeight);
    void close();

    // Geometry of the VNC framebuffer (scaled, rotated as the user sees it) and of the display.
    void setGeometry(const DisplayGeometry& geometry, uint32_t fbWidth, uint32_t fbHeight);

    void pointer(int buttonMask, int x, int y);
    void key(bool down, rfbKeySym keysym);
    // Releases anything held (client disconnected mid-press).
    void releaseAll();

  private:
    bool emit(int fd, uint16_t type, uint16_t code, int32_t value);
    void sync(int fd);
    void toNatural(int x, int y, int32_t* nx, int32_t* ny) const;
    void touch(bool down, int x, int y);
    void scroll(int x, int y, int direction);
    void keycode(uint16_t code, bool down);

    int mTouchFd = -1;
    int mKeyFd = -1;
    DisplayGeometry mGeometry;
    uint32_t mFbWidth = 1;
    uint32_t mFbHeight = 1;
    bool mTouching = false;
    int mLastButtons = 0;
    bool mShiftHeld = false;       // shift held by the client
    uint16_t mSyntheticShiftFor = 0;  // key we pressed shift for (released with it)
};

}  // namespace orinvnc
