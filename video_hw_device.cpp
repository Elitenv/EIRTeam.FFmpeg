#include "video_hw_device.h"

#include <chrono>
#include <mutex>
#include <thread>

#ifdef _WIN32
// Keep Windows headers out of the Godot translation units.
#include "libavutil/hwcontext_d3d11va.h"
#endif

namespace {
using Clock = std::chrono::steady_clock;

struct SharedDevice {
	std::mutex device_mutex;
	AVBufferRef *device = nullptr;
	VideoHWDevice::Acquisition info;
	Clock::time_point retry_after{};
	int last_error = 0;
	bool stopped = false;

	// Called by the warmup thread (out == nullptr) or a decoder worker.
	int acquire(AVBufferRef **out, VideoHWDevice::Acquisition *result) {
		std::lock_guard<std::mutex> lock(device_mutex);
		if (stopped) {
			return AVERROR_EXIT;
		}
#ifdef _WIN32
		if (device) {
			// Profile/stream errors must not evict a healthy device used by
			// other videos. Existing users of a removed device retain their refs.
			auto *ctx = reinterpret_cast<AVHWDeviceContext *>(device->data);
			auto *d3d = static_cast<AVD3D11VADeviceContext *>(ctx->hwctx);
			if (FAILED(d3d->device->GetDeviceRemovedReason())) {
				av_buffer_unref(&device);
			}
		}
#endif
		if (!device) {
			const auto start = Clock::now();
			if (start < retry_after) {
				return last_error;
			}
			last_error = av_hwdevice_ctx_create(&device, AV_HWDEVICE_TYPE_D3D11VA, nullptr, nullptr, 0);
			if (last_error < 0) {
				// Let the current stream fall back and avoid a burst of retries
				// when a skin opens several videos on an unavailable adapter.
				retry_after = Clock::now() + std::chrono::seconds(3);
				return last_error;
			}
			++info.generation;
			info.prewarmed = !out;
			info.create_us = std::chrono::duration_cast<std::chrono::microseconds>(Clock::now() - start).count();
		}
		if (out) {
			*result = info;
			*out = av_buffer_ref(device);
			if (!*out) {
				return AVERROR(ENOMEM);
			}
		}
		return 0;
	}
};

SharedDevice shared;
std::mutex warmup_mutex;
std::thread warmup;
bool shutting_down = false;
} // namespace

void VideoHWDevice::prewarm() {
#ifdef _WIN32
	// Never take device_mutex on the main thread. A finished worker remains
	// joinable until shutdown, so repeated requests are also cheap.
	std::lock_guard<std::mutex> lock(warmup_mutex);
	if (!shutting_down && !warmup.joinable()) {
		warmup = std::thread([]() { shared.acquire(nullptr, nullptr); });
	}
#endif
}

int VideoHWDevice::acquire(AVHWDeviceType type, AVBufferRef **out, Acquisition &info) {
	if (type != AV_HWDEVICE_TYPE_D3D11VA) {
		return AVERROR(ENOSYS);
	}
	return shared.acquire(out, &info);
}

void VideoHWDevice::shutdown() {
	std::lock_guard<std::mutex> lifecycle(warmup_mutex);
	shutting_down = true;
	if (warmup.joinable()) {
		warmup.join();
	}
	std::lock_guard<std::mutex> lock(shared.device_mutex);
	shared.stopped = true;
	av_buffer_unref(&shared.device);
}
