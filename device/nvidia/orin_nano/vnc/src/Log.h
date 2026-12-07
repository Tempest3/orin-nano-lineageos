// SPDX-License-Identifier: GPL-2.0-or-later
// orinvnc: logging. logcat on Android; stderr in the host test build (vnc/hosttest).
#pragma once

#ifndef LOG_TAG
#define LOG_TAG "orinvnc"
#endif

#ifdef __ANDROID__
#include <log/log.h>
#else
#include <cstdio>
#define ORINVNC_HOSTLOG(level, fmt, ...) fprintf(stderr, level " " LOG_TAG ": " fmt "\n", ##__VA_ARGS__)
#define ALOGI(fmt, ...) ORINVNC_HOSTLOG("I", fmt, ##__VA_ARGS__)
#define ALOGW(fmt, ...) ORINVNC_HOSTLOG("W", fmt, ##__VA_ARGS__)
#define ALOGE(fmt, ...) ORINVNC_HOSTLOG("E", fmt, ##__VA_ARGS__)
#endif
