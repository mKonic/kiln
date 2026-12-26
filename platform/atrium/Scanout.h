// GPU buffers another process can take: renderd's scanout buffers (atrium-os system/renderd/scanout.h),
// which this follows. Vulkan memory exported as dma-bufs, linear XRGB8888, and a fence for when the
// frame copied into one is done.
#pragma once

#include <hearth/Device.h>

#include <vulkan/vulkan.h>

#include <cstdint>
#include <string>

namespace kiln::atrium {

class Scanout {
public:
	// The device extensions it needs: ask for them (optional) when creating the device.
	static const char* const kExtensions[2];
	// For waiting on frames as sync_files (poll()) rather than Vulkan's own wait, which on
	// virtio (Venus) polls with growing sleeps: optional.
	static constexpr const char* kFenceExtension = "VK_KHR_external_fence_fd";

	~Scanout();
	// `count` buffers of width x height. False (with why) when the device cannot export them;
	// the caller keeps the readback path.
	bool init(hearth::Device& device, uint32_t width, uint32_t height, int count, std::string* error);
	int count() const { return count_; }
	int fd(int i) const { return buffers_[i].fd; }
	uint32_t pitch() const { return pitch_; }
	// Records the copy of `bgra` (a BGRA8 render target's colour texture) into buffer `i`: the part
	// from (x0, y0) to (x1, y1).
	void copy(VkCommandBuffer cmd, hearth::Texture& bgra, int i, int x0, int y0, int x1, int y1);
	// Waits until everything submitted so far has finished: a fence exported as a sync_file and
	// polled, where the device can; vkQueueWaitIdle otherwise.
	void wait_idle();
	// The same as a sync_file to hand on (the caller's to close) instead of waiting: -1 when it has
	// all finished, or where the device has none (then it has waited).
	int fence();

private:
	struct Buffer {
		VkBuffer buffer = VK_NULL_HANDLE;
		VkDeviceMemory memory = VK_NULL_HANDLE;
		int fd = -1;
	};
	static constexpr int kMax = 3;
	hearth::Device* dev_ = nullptr;
	PFN_vkGetFenceFdKHR get_fence_fd_ = nullptr;
	VkFence fence_ = VK_NULL_HANDLE;
	VkDevice vk_ = VK_NULL_HANDLE;
	Buffer buffers_[kMax];
	int count_ = 0;
	uint32_t width_ = 0, height_ = 0, pitch_ = 0;
};

}  // namespace kiln::atrium
