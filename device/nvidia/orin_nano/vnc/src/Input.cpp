// SPDX-License-Identifier: GPL-2.0-or-later
#define LOG_TAG "orinvnc"

#include "Input.h"

#include <fcntl.h>
#include <linux/input.h>
#include <linux/uinput.h>
#include <sys/ioctl.h>
#include <unistd.h>

#include <algorithm>
#include <cerrno>
#include <chrono>
#include <cstring>
#include <thread>

#include <android-base/properties.h>
#include <log/log.h>
#include <rfb/keysym.h>

namespace orinvnc {

namespace {

struct KeyMap {
    rfbKeySym keysym;
    uint16_t code;
    bool shift;
};

// Non-alphanumeric keysyms. Letters and digits are handled in code.
constexpr KeyMap kKeys[] = {
    {XK_space, KEY_SPACE, false},       {XK_Return, KEY_ENTER, false},      {XK_KP_Enter, KEY_ENTER, false},
    {XK_BackSpace, KEY_BACKSPACE, false}, {XK_Tab, KEY_TAB, false},        {XK_Escape, KEY_ESC, false},
    {XK_Delete, KEY_DELETE, false},     {XK_Insert, KEY_INSERT, false},     {XK_Home, KEY_HOME, false},
    {XK_End, KEY_END, false},           {XK_Page_Up, KEY_PAGEUP, false},    {XK_Page_Down, KEY_PAGEDOWN, false},
    {XK_Left, KEY_LEFT, false},         {XK_Right, KEY_RIGHT, false},       {XK_Up, KEY_UP, false},
    {XK_Down, KEY_DOWN, false},         {XK_Shift_L, KEY_LEFTSHIFT, false}, {XK_Shift_R, KEY_RIGHTSHIFT, false},
    {XK_Control_L, KEY_LEFTCTRL, false}, {XK_Control_R, KEY_RIGHTCTRL, false}, {XK_Alt_L, KEY_LEFTALT, false},
    {XK_Alt_R, KEY_RIGHTALT, false},    {XK_Meta_L, KEY_LEFTMETA, false},   {XK_Super_L, KEY_LEFTMETA, false},
    {XK_Caps_Lock, KEY_CAPSLOCK, false},
    {XK_F1, KEY_F1, false}, {XK_F2, KEY_F2, false}, {XK_F3, KEY_F3, false}, {XK_F4, KEY_F4, false},
    {XK_F5, KEY_F5, false}, {XK_F6, KEY_F6, false}, {XK_F7, KEY_F7, false}, {XK_F8, KEY_F8, false},
    {XK_F9, KEY_F9, false}, {XK_F10, KEY_F10, false}, {XK_F11, KEY_F11, false}, {XK_F12, KEY_F12, false},
    {XK_minus, KEY_MINUS, false},       {XK_underscore, KEY_MINUS, true},   {XK_equal, KEY_EQUAL, false},
    {XK_plus, KEY_EQUAL, true},         {XK_bracketleft, KEY_LEFTBRACE, false}, {XK_braceleft, KEY_LEFTBRACE, true},
    {XK_bracketright, KEY_RIGHTBRACE, false}, {XK_braceright, KEY_RIGHTBRACE, true},
    {XK_backslash, KEY_BACKSLASH, false}, {XK_bar, KEY_BACKSLASH, true},   {XK_semicolon, KEY_SEMICOLON, false},
    {XK_colon, KEY_SEMICOLON, true},    {XK_apostrophe, KEY_APOSTROPHE, false}, {XK_quotedbl, KEY_APOSTROPHE, true},
    {XK_grave, KEY_GRAVE, false},       {XK_asciitilde, KEY_GRAVE, true},   {XK_comma, KEY_COMMA, false},
    {XK_less, KEY_COMMA, true},         {XK_period, KEY_DOT, false},        {XK_greater, KEY_DOT, true},
    {XK_slash, KEY_SLASH, false},       {XK_question, KEY_SLASH, true},     {XK_exclam, KEY_1, true},
    {XK_at, KEY_2, true},               {XK_numbersign, KEY_3, true},       {XK_dollar, KEY_4, true},
    {XK_percent, KEY_5, true},          {XK_asciicircum, KEY_6, true},      {XK_ampersand, KEY_7, true},
    {XK_asterisk, KEY_8, true},         {XK_parenleft, KEY_9, true},        {XK_parenright, KEY_0, true},
};

constexpr uint16_t kLetters[] = {KEY_A, KEY_B, KEY_C, KEY_D, KEY_E, KEY_F, KEY_G, KEY_H, KEY_I,
                                 KEY_J, KEY_K, KEY_L, KEY_M, KEY_N, KEY_O, KEY_P, KEY_Q, KEY_R,
                                 KEY_S, KEY_T, KEY_U, KEY_V, KEY_W, KEY_X, KEY_Y, KEY_Z};
constexpr uint16_t kDigits[] = {KEY_0, KEY_1, KEY_2, KEY_3, KEY_4, KEY_5, KEY_6, KEY_7, KEY_8, KEY_9};

bool lookup(rfbKeySym ks, uint16_t* code, bool* shift) {
    if (ks >= XK_a && ks <= XK_z) { *code = kLetters[ks - XK_a]; *shift = false; return true; }
    if (ks >= XK_A && ks <= XK_Z) { *code = kLetters[ks - XK_A]; *shift = true; return true; }
    if (ks >= XK_0 && ks <= XK_9) { *code = kDigits[ks - XK_0]; *shift = false; return true; }
    for (const auto& k : kKeys) {
        if (k.keysym == ks) { *code = k.code; *shift = k.shift; return true; }
    }
    return false;
}

int createDevice(const char* name, uint16_t product, auto&& configure) {
    int fd = ::open("/dev/uinput", O_WRONLY | O_NONBLOCK | O_CLOEXEC);
    if (fd < 0) {
        ALOGE("input: open /dev/uinput: %s", strerror(errno));
        return -1;
    }
    if (!configure(fd)) {
        ::close(fd);
        return -1;
    }
    uinput_setup setup{};
    setup.id.bustype = BUS_VIRTUAL;
    setup.id.vendor = 0x18d1;  // Google; matches no vendor keylayout, so Generic.kl applies
    setup.id.product = product;
    setup.id.version = 1;
    strncpy(setup.name, name, UINPUT_MAX_NAME_SIZE - 1);
    if (ioctl(fd, UI_DEV_SETUP, &setup) < 0 || ioctl(fd, UI_DEV_CREATE) < 0) {
        ALOGE("input: create %s: %s", name, strerror(errno));
        ::close(fd);
        return -1;
    }
    return fd;
}

}  // namespace

Input::~Input() {
    close();
}

bool Input::open(uint32_t naturalWidth, uint32_t naturalHeight) {
    close();
    mTouchFd = createDevice("orinvnc-touch", 0x0001, [&](int fd) {
        ioctl(fd, UI_SET_EVBIT, EV_KEY);
        ioctl(fd, UI_SET_KEYBIT, BTN_TOUCH);
        ioctl(fd, UI_SET_EVBIT, EV_ABS);
        ioctl(fd, UI_SET_PROPBIT, INPUT_PROP_DIRECT);  // a touchscreen on the display, not a touchpad
        uinput_abs_setup abs{};
        abs.code = ABS_X;
        abs.absinfo.maximum = static_cast<int32_t>(naturalWidth) - 1;
        if (ioctl(fd, UI_ABS_SETUP, &abs) < 0) return false;
        abs = {};
        abs.code = ABS_Y;
        abs.absinfo.maximum = static_cast<int32_t>(naturalHeight) - 1;
        return ioctl(fd, UI_ABS_SETUP, &abs) == 0;
    });
    mKeyFd = createDevice("orinvnc-keyboard", 0x0002, [](int fd) {
        ioctl(fd, UI_SET_EVBIT, EV_KEY);
        for (int code = KEY_ESC; code <= KEY_F12; ++code) ioctl(fd, UI_SET_KEYBIT, code);
        for (int code : {KEY_HOME, KEY_END, KEY_PAGEUP, KEY_PAGEDOWN, KEY_LEFT, KEY_RIGHT, KEY_UP, KEY_DOWN,
                         KEY_INSERT, KEY_DELETE, KEY_LEFTMETA, KEY_BACK, KEY_HOMEPAGE, KEY_APPSELECT}) {
            ioctl(fd, UI_SET_KEYBIT, code);
        }
        return true;
    });
    if (mTouchFd < 0 || mKeyFd < 0) {
        close();
        return false;
    }
    ALOGI("input: uinput touchscreen %ux%u + keyboard", naturalWidth, naturalHeight);
    return true;
}

void Input::close() {
    releaseAll();
    for (int* fd : {&mTouchFd, &mKeyFd}) {
        if (*fd >= 0) {
            ioctl(*fd, UI_DEV_DESTROY);
            ::close(*fd);
            *fd = -1;
        }
    }
}

void Input::setGeometry(const DisplayGeometry& geometry, uint32_t fbWidth, uint32_t fbHeight) {
    mGeometry = geometry;
    mFbWidth = fbWidth ? fbWidth : 1;
    mFbHeight = fbHeight ? fbHeight : 1;
}

bool Input::emit(int fd, uint16_t type, uint16_t code, int32_t value) {
    if (fd < 0) return false;
    input_event ev{};
    ev.type = type;
    ev.code = code;
    ev.value = value;
    return write(fd, &ev, sizeof(ev)) == static_cast<ssize_t>(sizeof(ev));
}

void Input::sync(int fd) {
    emit(fd, EV_SYN, SYN_REPORT, 0);
}

// Framebuffer point (scaled, rotated as the user sees it) -> panel coordinates. Android rotates raw touchscreen
// coordinates by the display orientation (InputReader, orientation-aware internal touchscreen); this is the inverse.
// A logical size that differs from the panel (`wm size`, e.g. a portrait phone screen on a landscape monitor) is
// shown scaled to fit and centered, and touches outside that area are dropped: map into the same area, with the
// integer math of LogicalDisplay::configureDisplayLocked. Same size (the Orin's headless display): no change.
void Input::toNatural(int x, int y, int32_t* nx, int32_t* ny) const {
    const int64_t lw = mGeometry.logicalWidth, lh = mGeometry.logicalHeight;
    const int64_t w = mGeometry.naturalWidth, h = mGeometry.naturalHeight;
    const bool sideways = mGeometry.orientation == android::ui::ROTATION_90 ||
                          mGeometry.orientation == android::ui::ROTATION_270;
    const int64_t pw = sideways ? h : w, ph = sideways ? w : h;  // panel as oriented on screen
    int64_t dw = pw, dh = ph;
    if (pw * lh < ph * lw) {
        dh = lh * pw / lw;  // letterbox: bars top and bottom
    } else {
        dw = lw * ph / lh;  // pillarbox: bars left and right
    }
    const int64_t left = (pw - dw) / 2, top = (ph - dh) / 2;
    const int64_t fx = std::clamp<int64_t>(static_cast<int64_t>(x) * lw / mFbWidth, 0, lw - 1);
    const int64_t fy = std::clamp<int64_t>(static_cast<int64_t>(y) * lh / mFbHeight, 0, lh - 1);
    const int64_t lx = left + fx * dw / lw, ly = top + fy * dh / lh;
    int64_t rx = lx, ry = ly;
    switch (mGeometry.orientation) {
        case android::ui::ROTATION_90:  rx = w - 1 - ly; ry = lx; break;
        case android::ui::ROTATION_180: rx = w - 1 - lx; ry = h - 1 - ly; break;
        case android::ui::ROTATION_270: rx = ly; ry = h - 1 - lx; break;
        default: break;
    }
    *nx = static_cast<int32_t>(std::clamp<int64_t>(rx, 0, w - 1));
    *ny = static_cast<int32_t>(std::clamp<int64_t>(ry, 0, h - 1));
}

void Input::touch(bool down, int x, int y) {
    int32_t nx, ny;
    toNatural(x, y, &nx, &ny);
    emit(mTouchFd, EV_ABS, ABS_X, nx);
    emit(mTouchFd, EV_ABS, ABS_Y, ny);
    if (down != mTouching) emit(mTouchFd, EV_KEY, BTN_TOUCH, down ? 1 : 0);
    sync(mTouchFd);
    mTouching = down;
}

// Wheel: a short vertical swipe at the pointer (no finger may be down already).
void Input::scroll(int x, int y, int direction) {
    if (mTouching) return;
    const int step = static_cast<int>(mFbHeight / 40) * direction;
    touch(true, x, y);
    for (int i = 1; i <= 4; ++i) {
        std::this_thread::sleep_for(std::chrono::milliseconds(8));
        touch(true, x, y + step * i);
    }
    touch(false, x, y + step * 4);
}

void Input::pointer(int buttonMask, int x, int y) {
    const bool left = buttonMask & 1;
    if (left || mTouching) touch(left, x, y);  // down, drag, or release

    const int pressed = buttonMask & ~mLastButtons;
    // Right/middle: no action by default (vncflinger mapped them to BACK / KEY_END; RealVNC on iOS sends them for
    // two-/three-finger taps). persist.orinvnc.right_button=back makes right click BACK.
    if ((pressed & 4) && android::base::GetProperty("persist.orinvnc.right_button", "") == "back") {
        keycode(KEY_BACK, true);
        keycode(KEY_BACK, false);
    }
    if (pressed & 8) scroll(x, y, +1);   // wheel up: content moves down
    if (pressed & 16) scroll(x, y, -1);  // wheel down
    mLastButtons = buttonMask;
}

void Input::keycode(uint16_t code, bool down) {
    emit(mKeyFd, EV_KEY, code, down ? 1 : 0);
    sync(mKeyFd);
}

void Input::key(bool down, rfbKeySym keysym) {
    uint16_t code;
    bool shift;
    if (!lookup(keysym, &code, &shift)) {
        if (down) ALOGV("input: unmapped keysym 0x%x", keysym);
        return;
    }
    if (code == KEY_LEFTSHIFT || code == KEY_RIGHTSHIFT) mShiftHeld = down;
    if (down) {
        if (shift && !mShiftHeld && mSyntheticShiftFor == 0) {
            keycode(KEY_LEFTSHIFT, true);
            mSyntheticShiftFor = code;
        }
        keycode(code, true);
    } else {
        keycode(code, false);
        if (mSyntheticShiftFor == code) {
            keycode(KEY_LEFTSHIFT, false);
            mSyntheticShiftFor = 0;
        }
    }
}

void Input::releaseAll() {
    if (mTouching) touch(false, 0, 0);
    if (mSyntheticShiftFor) {
        keycode(KEY_LEFTSHIFT, false);
        mSyntheticShiftFor = 0;
    }
    mLastButtons = 0;
}

}  // namespace orinvnc
