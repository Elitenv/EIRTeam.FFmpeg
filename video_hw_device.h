#ifndef VIDEO_HW_DEVICE_H
#define VIDEO_HW_DEVICE_H

extern "C" {
#include "libavutil/hwcontext.h"
}

// A single process-wide reference. Each AVCodecContext owns its own reference,
// decoder and surface pool. Only the media workers may wait for device creation.
namespace VideoHWDevice {
struct Acquisition {
	int generation = 0;
	bool prewarmed = false;
	int64_t create_us = 0;
};

void prewarm();
int acquire(AVHWDeviceType type, AVBufferRef **out, Acquisition &info);
void shutdown();
} // namespace VideoHWDevice

#endif
