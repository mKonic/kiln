#include "Scanout.h"

#include <hearth/vulkan/Native.h>

#include <poll.h>
#include <unistd.h>

namespace kiln::atrium {

const char* const Scanout::kExtensions[2] = {VK_KHR_EXTERNAL_MEMORY_FD_EXTENSION_NAME, VK_EXT_EXTERNAL_MEMORY_DMA_BUF_EXTENSION_NAME};

Scanout::~Scanout() {
	if (fence_) vkDestroyFence(vk_, fence_, nullptr);
	for (Buffer& b : buffers_) {
		if (b.fd >= 0) close(b.fd);
		if (b.buffer) vkDestroyBuffer(vk_, b.buffer, nullptr);
		if (b.memory) vkFreeMemory(vk_, b.memory, nullptr);
	}
}

bool Scanout::init(hearth::Device& device, uint32_t width, uint32_t height, int count, std::string* error) {
	auto fail = [&](const std::string& why) {
		if (error) *error = why;
		return false;
	};
	for (const char* e : kExtensions)
		if (!device.Caps().HasExtension(e)) return fail(std::string("no ") + e);
	const auto& h = hearth::vk::Native(device);
	auto get_fd = reinterpret_cast<PFN_vkGetMemoryFdKHR>(vkGetDeviceProcAddr(h.device, "vkGetMemoryFdKHR"));
	if (!get_fd) return fail("no vkGetMemoryFdKHR");
	dev_ = &device, vk_ = h.device;
	if (device.Caps().HasExtension(kFenceExtension)) {
		get_fence_fd_ = reinterpret_cast<PFN_vkGetFenceFdKHR>(vkGetDeviceProcAddr(h.device, "vkGetFenceFdKHR"));
		VkExportFenceCreateInfo ex{VK_STRUCTURE_TYPE_EXPORT_FENCE_CREATE_INFO};
		ex.handleTypes = VK_EXTERNAL_FENCE_HANDLE_TYPE_SYNC_FD_BIT;
		VkFenceCreateInfo fi{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO, &ex};
		if (!get_fence_fd_ || vkCreateFence(vk_, &fi, nullptr, &fence_) != VK_SUCCESS) get_fence_fd_ = nullptr, fence_ = VK_NULL_HANDLE;
	}
	// Rows 256-byte aligned: what display engines and GPUs import linear buffers at (NVIDIA's,
	// the emulator's host, reads a 3216-byte pitch as if it were padded).
	width_ = width, height_ = height, pitch_ = (width * 4 + 255) & ~255u;
	VkPhysicalDeviceMemoryProperties mem;
	vkGetPhysicalDeviceMemoryProperties(h.physicalDevice, &mem);
	for (int i = 0; i < count && i < kMax; ++i) {
		Buffer& b = buffers_[i];
		VkExternalMemoryBufferCreateInfo ext{VK_STRUCTURE_TYPE_EXTERNAL_MEMORY_BUFFER_CREATE_INFO};
		ext.handleTypes = VK_EXTERNAL_MEMORY_HANDLE_TYPE_DMA_BUF_BIT_EXT;
		VkBufferCreateInfo info{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, &ext};
		info.size = VkDeviceSize(pitch_) * height_;
		info.usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT;
		info.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
		if (vkCreateBuffer(vk_, &info, nullptr, &b.buffer) != VK_SUCCESS) return fail("vkCreateBuffer (exportable)");
		VkMemoryRequirements req;
		vkGetBufferMemoryRequirements(vk_, b.buffer, &req);
		// Device-local where the device has it for this buffer: the display reads it, not the CPU.
		uint32_t type = UINT32_MAX;
		for (uint32_t t = 0; t < mem.memoryTypeCount; ++t)
			if ((req.memoryTypeBits & (1u << t)) && (mem.memoryTypes[t].propertyFlags & VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT)) {
				type = t;
				break;
			}
		for (uint32_t t = 0; type == UINT32_MAX && t < mem.memoryTypeCount; ++t)
			if (req.memoryTypeBits & (1u << t)) type = t;
		if (type == UINT32_MAX) return fail("no memory type for an exportable buffer");
		VkMemoryDedicatedAllocateInfo dedicated{VK_STRUCTURE_TYPE_MEMORY_DEDICATED_ALLOCATE_INFO};
		dedicated.buffer = b.buffer;
		VkExportMemoryAllocateInfo exp{VK_STRUCTURE_TYPE_EXPORT_MEMORY_ALLOCATE_INFO, &dedicated};
		exp.handleTypes = VK_EXTERNAL_MEMORY_HANDLE_TYPE_DMA_BUF_BIT_EXT;
		VkMemoryAllocateInfo alloc{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, &exp};
		alloc.allocationSize = req.size;
		alloc.memoryTypeIndex = type;
		if (VkResult r = vkAllocateMemory(vk_, &alloc, nullptr, &b.memory); r != VK_SUCCESS)
			return fail(std::string("vkAllocateMemory (exportable): ") + hearth::vk::ResultName(r));
		if (vkBindBufferMemory(vk_, b.buffer, b.memory, 0) != VK_SUCCESS) return fail("vkBindBufferMemory");
		VkMemoryGetFdInfoKHR get{VK_STRUCTURE_TYPE_MEMORY_GET_FD_INFO_KHR};
		get.memory = b.memory;
		get.handleType = VK_EXTERNAL_MEMORY_HANDLE_TYPE_DMA_BUF_BIT_EXT;
		if (VkResult r = get_fd(vk_, &get, &b.fd); r != VK_SUCCESS)
			return fail(std::string("vkGetMemoryFdKHR: ") + hearth::vk::ResultName(r));
		count_ = i + 1;
	}
	return true;
}

int Scanout::fence() {
	VkQueue q = hearth::vk::Native(*dev_).graphicsQueue;
	if (fence_) {
		// An empty submission signals after everything before it on the queue.
		vkResetFences(vk_, 1, &fence_);
		VkSubmitInfo none{VK_STRUCTURE_TYPE_SUBMIT_INFO};
		VkFenceGetFdInfoKHR gi{VK_STRUCTURE_TYPE_FENCE_GET_FD_INFO_KHR};
		gi.fence = fence_, gi.handleType = VK_EXTERNAL_FENCE_HANDLE_TYPE_SYNC_FD_BIT;
		int fd = -1;
		if (vkQueueSubmit(q, 1, &none, fence_) == VK_SUCCESS && get_fence_fd_(vk_, &gi, &fd) == VK_SUCCESS) return fd;
	}
	vkQueueWaitIdle(q);
	return -1;
}

void Scanout::wait_idle() {
	// A sync_file's poll wakes the moment the kernel's fence does.
	if (int fd = fence(); fd >= 0) {
		pollfd p{fd, POLLIN, 0};
		poll(&p, 1, 1000);
		close(fd);
	}
}

void Scanout::copy(VkCommandBuffer cmd, hearth::Texture& bgra, int i, int x0, int y0, int x1, int y1) {
	VkImage image = hearth::vk::RawImage(bgra);
	VkImageLayout was = hearth::vk::ImageLayout(bgra);
	hearth::vk::TransitionImage(cmd, image, was, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
	VkBufferImageCopy region{};
	region.bufferOffset = VkDeviceSize(y0) * pitch_ + VkDeviceSize(x0) * 4;
	region.bufferRowLength = pitch_ / 4;
	region.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
	region.imageOffset = {x0, y0, 0};
	region.imageExtent = {uint32_t(x1 - x0), uint32_t(y1 - y0), 1};
	vkCmdCopyImageToBuffer(cmd, image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, buffers_[i].buffer, 1, &region);
	// Finished before anything outside Vulkan reads it (the caller waits for the queue too).
	VkBufferMemoryBarrier done{VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER};
	done.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
	done.dstAccessMask = VK_ACCESS_MEMORY_READ_BIT;
	done.srcQueueFamilyIndex = done.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
	done.buffer = buffers_[i].buffer;
	done.size = VK_WHOLE_SIZE;
	vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, 0, 0, nullptr, 1, &done, 0, nullptr);
	// Back to where hearth left it, so its next pass that samples it starts right.
	VkImageLayout back = was == VK_IMAGE_LAYOUT_UNDEFINED ? VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL : was;
	hearth::vk::TransitionImage(cmd, image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, back);
	hearth::vk::SetImageLayout(bgra, back);
}

}  // namespace kiln::atrium
