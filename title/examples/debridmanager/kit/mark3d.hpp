// Debrid Manager - the startup mark drawn as a lit 3D mesh with Vulkan.
//
// The mark (core/mark_geometry.hpp: a graphite D and three amber strands) is rendered into an image of its
// own each frame, with 4x multisampling when the device has it, and the kit draws that image into its frame
// like any texture (renderer.import_texture, then DrawList::image). The program calls record() from the
// `offscreen` callback of KitExample::buildKitCommandBuffer, so the pass runs ahead of the kit's own.
#pragma once

#include "../core/mark_geometry.hpp"

#include <vulkan/vulkan.h>

#include <cstdint>
#include <vector>

namespace dm::ui {

class Mark3D {
public:
	static constexpr uint32_t kSize = 1280; // the image is kSize x kSize pixels

	Mark3D() = default;
	Mark3D(const Mark3D &) = delete;
	Mark3D &operator=(const Mark3D &) = delete;
	~Mark3D() { release(); }

	// frames: the frames in flight (the program's maxConcurrentFrames). Returns false (and logs) if something
	// fails; the mark then simply does not draw.
	bool init(VkPhysicalDevice physical, VkDevice device, VkPipelineCache cache, uint32_t frames);
	void release();
	bool ready() const { return ready_; }

	// Fills the frame's vertex buffer from the animation's pose and records the pass into cmd (outside any
	// render pass). Afterwards view() is in SHADER_READ_ONLY_OPTIMAL.
	void record(VkCommandBuffer cmd, uint32_t frame, const mark::MarkAnim &anim);

	VkImageView view() const { return resolve_view_; }

private:
	struct Buffer {
		VkBuffer buffer = VK_NULL_HANDLE;
		VkDeviceMemory memory = VK_NULL_HANDLE;
		void *mapped = nullptr;
		VkDeviceSize size = 0;
	};
	struct Image {
		VkImage image = VK_NULL_HANDLE;
		VkDeviceMemory memory = VK_NULL_HANDLE;
		VkImageView view = VK_NULL_HANDLE;
	};

	uint32_t memory_type(uint32_t bits, VkMemoryPropertyFlags wanted) const;
	bool make_buffer(Buffer &buffer, VkDeviceSize size, VkBufferUsageFlags usage);
	bool make_image(Image &image, VkFormat format, VkImageUsageFlags usage, VkSampleCountFlagBits samples, VkImageAspectFlags aspect);
	void destroy(Buffer &buffer);
	void destroy(Image &image);

	VkPhysicalDevice physical_ = VK_NULL_HANDLE;
	VkDevice device_ = VK_NULL_HANDLE;
	VkFormat depth_format_ = VK_FORMAT_UNDEFINED;
	VkSampleCountFlagBits samples_ = VK_SAMPLE_COUNT_1_BIT;
	VkPhysicalDeviceMemoryProperties memory_{};

	Image msaa_color_, msaa_depth_, resolve_;
	VkImageView resolve_view_ = VK_NULL_HANDLE;
	VkRenderPass pass_ = VK_NULL_HANDLE;
	VkFramebuffer framebuffer_ = VK_NULL_HANDLE;
	VkPipelineLayout layout_ = VK_NULL_HANDLE;
	VkPipeline pipeline_ = VK_NULL_HANDLE;
	VkShaderModule vert_ = VK_NULL_HANDLE, frag_ = VK_NULL_HANDLE;

	std::vector<Buffer> vertices_; // one per frame in flight: the strands move
	Buffer indices_;
	uint32_t index_count_ = 0;
	uint32_t vertex_count_ = 0;
	uint32_t body_vertices_ = 0;
	bool ready_ = false;
};

} // namespace dm::ui
