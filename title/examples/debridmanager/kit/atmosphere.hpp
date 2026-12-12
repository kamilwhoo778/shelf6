// Debrid Manager - the atmosphere: the landscape, the fog, the amber light that follows the focus (and its bloom around the focused
// card, which the cards are drawn over), the calm graphite
// behind the rail and the strip, drawn by one fragment shader into an image of its own (the way mark3d.cpp renders the
// startup mark), which the kit then draws first in the frame like any texture (renderer.import_texture, DrawList::image).
//
// One pass, 1920x1080 (the canvas), opaque; shaders/glsl/debridmanager/atmosphere.frag. It owns its own copy of the
// landscape (the kit's texture cannot be sampled by a pipeline the kit does not own). When init() fails, the shell
// falls back to the old picture of the landscape with soft blobs for the fog and the light.
#pragma once

#include <vulkan/vulkan.h>

#include <cstdint>

namespace dm::ui {

// What the shader is given each frame: all of it uniforms, nothing else (core/light.hpp says where the light is and how strong)
struct AtmosphereParams {
	float time = 0.0f;          // seconds; stands still under Reduce motion (fog and shafts stop)
	float light_x = 960.0f;     // the focus, in canvas pixels (the centre of the lit item)
	float light_y = 540.0f;
	// the lit item (the focused card) for the bloom that spills out of its edge: canvas pixels, and how much of it there is
	float focus_x = 0.0f, focus_y = 0.0f, focus_w = 0.0f, focus_h = 0.0f;
	float focus_radius = 22.0f;
	float focus_reach = 1.0f;   // 1 for a card .. 0.45 for a chip: the bloom's size
	float bloom = 0.0f;         // 0 .. 1.1: its strength (0: none; follows the light's breathing)
	float strength = 1.0f;      // 0.9 .. 1.1: the light's breathing (1.0 while Reduce motion is on)
	float shell = 1.0f;         // 0..1: how much the calm graphite areas are up (0 on the startup screen)
	bool reduced = false;       // Reduce motion: the shafts stand still
	float drift_x = 0.0f;       // the landscape's slow drift, in pixels
	float drift_y = 0.0f;
};

class Atmosphere {
public:
	static constexpr uint32_t kWidth = 1920;
	static constexpr uint32_t kHeight = 1080;

	Atmosphere() = default;
	Atmosphere(const Atmosphere &) = delete;
	Atmosphere &operator=(const Atmosphere &) = delete;
	~Atmosphere() { release(); }

	// rgba: the landscape, width x height, top row first. Returns false (and logs) if something fails; the atmosphere
	// then simply does not draw.
	bool init(VkPhysicalDevice physical, VkDevice device, VkQueue queue, uint32_t queue_family, VkPipelineCache cache, const uint8_t *rgba, int width,
	          int height);
	void release();
	bool ready() const { return ready_; }

	// Records the pass into cmd (outside any render pass). Afterwards view() is in SHADER_READ_ONLY_OPTIMAL.
	void record(VkCommandBuffer cmd, const AtmosphereParams &params);

	VkImageView view() const { return target_view_; }

private:
	uint32_t memory_type(uint32_t bits, VkMemoryPropertyFlags wanted) const;
	bool make_image(VkImage &image, VkDeviceMemory &memory, VkImageView &view, uint32_t width, uint32_t height, VkImageUsageFlags usage);
	bool upload_landscape(VkQueue queue, uint32_t queue_family, const uint8_t *rgba, int width, int height);

	VkPhysicalDevice physical_ = VK_NULL_HANDLE;
	VkDevice device_ = VK_NULL_HANDLE;
	VkPhysicalDeviceMemoryProperties memory_{};

	VkImage land_ = VK_NULL_HANDLE, target_ = VK_NULL_HANDLE;
	VkDeviceMemory land_memory_ = VK_NULL_HANDLE, target_memory_ = VK_NULL_HANDLE;
	VkImageView land_view_ = VK_NULL_HANDLE, target_view_ = VK_NULL_HANDLE;
	VkSampler sampler_ = VK_NULL_HANDLE;
	VkDescriptorSetLayout set_layout_ = VK_NULL_HANDLE;
	VkDescriptorPool pool_ = VK_NULL_HANDLE;
	VkDescriptorSet set_ = VK_NULL_HANDLE;
	VkRenderPass pass_ = VK_NULL_HANDLE;
	VkFramebuffer framebuffer_ = VK_NULL_HANDLE;
	VkPipelineLayout layout_ = VK_NULL_HANDLE;
	VkPipeline pipeline_ = VK_NULL_HANDLE;
	VkShaderModule vert_ = VK_NULL_HANDLE, frag_ = VK_NULL_HANDLE;
	bool ready_ = false;
};

} // namespace dm::ui
