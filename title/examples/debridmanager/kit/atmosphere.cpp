#include "atmosphere.hpp"

#include <cstdio>
#include <cstring>

namespace dm::ui {

namespace {
#include "atmosphere_frag.inc"
#include "atmosphere_vert.inc"

struct Push {
	float a[4]; // time, light x, light y, strength
	float b[4]; // shell, reduced motion, drift x, drift y
	float c[4]; // target width, height
	float d[4]; // the lit item: x, y, width, height
	float e[4]; // its corner radius, reach, bloom
};
static_assert(sizeof(Push) == 80, "push constants must fit the 128 bytes every device has");

bool ok(VkResult r, const char *what) {
	if (r == VK_SUCCESS)
		return true;
	std::fprintf(stderr, "Atmosphere: %s failed (%d)\n", what, static_cast<int>(r));
	return false;
}

} // namespace

uint32_t Atmosphere::memory_type(uint32_t bits, VkMemoryPropertyFlags wanted) const {
	for (uint32_t i = 0; i < memory_.memoryTypeCount; i++)
		if ((bits & (1u << i)) && (memory_.memoryTypes[i].propertyFlags & wanted) == wanted)
			return i;
	return UINT32_MAX;
}

bool Atmosphere::make_image(VkImage &image, VkDeviceMemory &memory, VkImageView &view, uint32_t width, uint32_t height, VkImageUsageFlags usage) {
	VkImageCreateInfo info{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
	info.imageType = VK_IMAGE_TYPE_2D;
	info.format = VK_FORMAT_R8G8B8A8_UNORM;
	info.extent = {width, height, 1};
	info.mipLevels = 1;
	info.arrayLayers = 1;
	info.samples = VK_SAMPLE_COUNT_1_BIT;
	info.tiling = VK_IMAGE_TILING_OPTIMAL;
	info.usage = usage;
	info.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
	info.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
	if (!ok(vkCreateImage(device_, &info, nullptr, &image), "vkCreateImage"))
		return false;
	VkMemoryRequirements req;
	vkGetImageMemoryRequirements(device_, image, &req);
	VkMemoryAllocateInfo alloc{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
	alloc.allocationSize = req.size;
	alloc.memoryTypeIndex = memory_type(req.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
	if (alloc.memoryTypeIndex == UINT32_MAX)
		alloc.memoryTypeIndex = memory_type(req.memoryTypeBits, 0);
	if (!ok(vkAllocateMemory(device_, &alloc, nullptr, &memory), "vkAllocateMemory"))
		return false;
	vkBindImageMemory(device_, image, memory, 0);
	VkImageViewCreateInfo vi{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
	vi.image = image;
	vi.viewType = VK_IMAGE_VIEW_TYPE_2D;
	vi.format = info.format;
	vi.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
	return ok(vkCreateImageView(device_, &vi, nullptr, &view), "vkCreateImageView");
}

// The landscape goes up once, through a staging buffer, and rests in SHADER_READ_ONLY_OPTIMAL
bool Atmosphere::upload_landscape(VkQueue queue, uint32_t queue_family, const uint8_t *rgba, int width, int height) {
	const VkDeviceSize bytes = static_cast<VkDeviceSize>(width) * static_cast<VkDeviceSize>(height) * 4;
	VkBuffer staging = VK_NULL_HANDLE;
	VkDeviceMemory staging_memory = VK_NULL_HANDLE;
	VkCommandPool pool = VK_NULL_HANDLE;
	bool good = false;
	do {
		VkBufferCreateInfo bi{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
		bi.size = bytes;
		bi.usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT;
		bi.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
		if (!ok(vkCreateBuffer(device_, &bi, nullptr, &staging), "staging buffer"))
			break;
		VkMemoryRequirements req;
		vkGetBufferMemoryRequirements(device_, staging, &req);
		VkMemoryAllocateInfo alloc{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
		alloc.allocationSize = req.size;
		alloc.memoryTypeIndex = memory_type(req.memoryTypeBits, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
		if (alloc.memoryTypeIndex == UINT32_MAX || !ok(vkAllocateMemory(device_, &alloc, nullptr, &staging_memory), "staging memory"))
			break;
		vkBindBufferMemory(device_, staging, staging_memory, 0);
		void *mapped = nullptr;
		if (!ok(vkMapMemory(device_, staging_memory, 0, bytes, 0, &mapped), "vkMapMemory"))
			break;
		std::memcpy(mapped, rgba, static_cast<size_t>(bytes));
		vkUnmapMemory(device_, staging_memory);

		VkCommandPoolCreateInfo pi{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
		pi.flags = VK_COMMAND_POOL_CREATE_TRANSIENT_BIT;
		pi.queueFamilyIndex = queue_family;
		if (!ok(vkCreateCommandPool(device_, &pi, nullptr, &pool), "command pool"))
			break;
		VkCommandBufferAllocateInfo ai{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
		ai.commandPool = pool;
		ai.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
		ai.commandBufferCount = 1;
		VkCommandBuffer cmd = VK_NULL_HANDLE;
		if (!ok(vkAllocateCommandBuffers(device_, &ai, &cmd), "command buffer"))
			break;
		VkCommandBufferBeginInfo begin{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
		begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
		vkBeginCommandBuffer(cmd, &begin);
		VkImageMemoryBarrier barrier{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
		barrier.srcQueueFamilyIndex = barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
		barrier.image = land_;
		barrier.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
		barrier.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
		barrier.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
		barrier.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
		vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0, nullptr, 1, &barrier);
		VkBufferImageCopy copy{};
		copy.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
		copy.imageExtent = {static_cast<uint32_t>(width), static_cast<uint32_t>(height), 1};
		vkCmdCopyBufferToImage(cmd, staging, land_, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &copy);
		barrier.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
		barrier.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
		barrier.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
		barrier.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
		vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, 0, 0, nullptr, 0, nullptr, 1, &barrier);
		vkEndCommandBuffer(cmd);
		VkSubmitInfo submit{VK_STRUCTURE_TYPE_SUBMIT_INFO};
		submit.commandBufferCount = 1;
		submit.pCommandBuffers = &cmd;
		if (!ok(vkQueueSubmit(queue, 1, &submit, VK_NULL_HANDLE), "vkQueueSubmit") || !ok(vkQueueWaitIdle(queue), "vkQueueWaitIdle"))
			break;
		good = true;
	} while (false);
	if (pool)
		vkDestroyCommandPool(device_, pool, nullptr);
	if (staging)
		vkDestroyBuffer(device_, staging, nullptr);
	if (staging_memory)
		vkFreeMemory(device_, staging_memory, nullptr);
	return good;
}

bool Atmosphere::init(VkPhysicalDevice physical, VkDevice device, VkQueue queue, uint32_t queue_family, VkPipelineCache cache, const uint8_t *rgba,
                      int width, int height) {
	release();
	if (!rgba || width <= 0 || height <= 0)
		return false;
	physical_ = physical;
	device_ = device;
	vkGetPhysicalDeviceMemoryProperties(physical_, &memory_);

	if (!make_image(land_, land_memory_, land_view_, static_cast<uint32_t>(width), static_cast<uint32_t>(height),
	                VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT) ||
	    !upload_landscape(queue, queue_family, rgba, width, height))
		return release(), false;
	if (!make_image(target_, target_memory_, target_view_, kWidth, kHeight, VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT))
		return release(), false;

	VkSamplerCreateInfo si{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
	si.magFilter = si.minFilter = VK_FILTER_LINEAR;
	si.addressModeU = si.addressModeV = si.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
	if (!ok(vkCreateSampler(device_, &si, nullptr, &sampler_), "sampler"))
		return release(), false;
	VkDescriptorSetLayoutBinding binding{0, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr};
	VkDescriptorSetLayoutCreateInfo li{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
	li.bindingCount = 1;
	li.pBindings = &binding;
	if (!ok(vkCreateDescriptorSetLayout(device_, &li, nullptr, &set_layout_), "descriptor set layout"))
		return release(), false;
	VkDescriptorPoolSize size{VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1};
	VkDescriptorPoolCreateInfo di{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
	di.maxSets = 1;
	di.poolSizeCount = 1;
	di.pPoolSizes = &size;
	if (!ok(vkCreateDescriptorPool(device_, &di, nullptr, &pool_), "descriptor pool"))
		return release(), false;
	VkDescriptorSetAllocateInfo ai{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
	ai.descriptorPool = pool_;
	ai.descriptorSetCount = 1;
	ai.pSetLayouts = &set_layout_;
	if (!ok(vkAllocateDescriptorSets(device_, &ai, &set_), "descriptor set"))
		return release(), false;
	VkDescriptorImageInfo image_info{sampler_, land_view_, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
	VkWriteDescriptorSet write{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
	write.dstSet = set_;
	write.descriptorCount = 1;
	write.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
	write.pImageInfo = &image_info;
	vkUpdateDescriptorSets(device_, 1, &write, 0, nullptr);

	// The pass writes every pixel, so nothing is loaded; the image ends readable by the kit's shaders. The dependencies order
	// this frame's pass after the last frame's reads of the same image and before this frame's.
	VkAttachmentDescription att{};
	att.format = VK_FORMAT_R8G8B8A8_UNORM;
	att.samples = VK_SAMPLE_COUNT_1_BIT;
	att.loadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
	att.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
	att.stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
	att.stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
	att.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
	att.finalLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
	VkAttachmentReference colour_ref{0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL};
	VkSubpassDescription sub{};
	sub.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
	sub.colorAttachmentCount = 1;
	sub.pColorAttachments = &colour_ref;
	VkSubpassDependency deps[2]{};
	deps[0].srcSubpass = VK_SUBPASS_EXTERNAL;
	deps[0].dstSubpass = 0;
	deps[0].srcStageMask = VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
	deps[0].dstStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
	deps[0].srcAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
	deps[0].dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
	deps[1].srcSubpass = 0;
	deps[1].dstSubpass = VK_SUBPASS_EXTERNAL;
	deps[1].srcStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
	deps[1].dstStageMask = VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT;
	deps[1].srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
	deps[1].dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
	VkRenderPassCreateInfo rp{VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO};
	rp.attachmentCount = 1;
	rp.pAttachments = &att;
	rp.subpassCount = 1;
	rp.pSubpasses = &sub;
	rp.dependencyCount = 2;
	rp.pDependencies = deps;
	if (!ok(vkCreateRenderPass(device_, &rp, nullptr, &pass_), "vkCreateRenderPass"))
		return release(), false;
	VkFramebufferCreateInfo fb{VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO};
	fb.renderPass = pass_;
	fb.attachmentCount = 1;
	fb.pAttachments = &target_view_;
	fb.width = kWidth;
	fb.height = kHeight;
	fb.layers = 1;
	if (!ok(vkCreateFramebuffer(device_, &fb, nullptr, &framebuffer_), "vkCreateFramebuffer"))
		return release(), false;

	VkShaderModuleCreateInfo sm{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
	sm.codeSize = sizeof dm_atmosphere_vert_spv;
	sm.pCode = dm_atmosphere_vert_spv;
	if (!ok(vkCreateShaderModule(device_, &sm, nullptr, &vert_), "vertex shader"))
		return release(), false;
	sm.codeSize = sizeof dm_atmosphere_frag_spv;
	sm.pCode = dm_atmosphere_frag_spv;
	if (!ok(vkCreateShaderModule(device_, &sm, nullptr, &frag_), "fragment shader"))
		return release(), false;
	VkPushConstantRange push{VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(Push)};
	VkPipelineLayoutCreateInfo pl{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
	pl.setLayoutCount = 1;
	pl.pSetLayouts = &set_layout_;
	pl.pushConstantRangeCount = 1;
	pl.pPushConstantRanges = &push;
	if (!ok(vkCreatePipelineLayout(device_, &pl, nullptr, &layout_), "pipeline layout"))
		return release(), false;

	VkPipelineShaderStageCreateInfo stages[2]{};
	stages[0].sType = stages[1].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
	stages[0].stage = VK_SHADER_STAGE_VERTEX_BIT;
	stages[0].module = vert_;
	stages[0].pName = "main";
	stages[1].stage = VK_SHADER_STAGE_FRAGMENT_BIT;
	stages[1].module = frag_;
	stages[1].pName = "main";
	VkPipelineVertexInputStateCreateInfo vi{VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
	VkPipelineInputAssemblyStateCreateInfo ia{VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO};
	ia.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
	VkViewport viewport{0, 0, static_cast<float>(kWidth), static_cast<float>(kHeight), 0.0f, 1.0f};
	VkRect2D scissor{{0, 0}, {kWidth, kHeight}};
	VkPipelineViewportStateCreateInfo vp{VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO};
	vp.viewportCount = vp.scissorCount = 1;
	vp.pViewports = &viewport;
	vp.pScissors = &scissor;
	VkPipelineRasterizationStateCreateInfo rs{VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO};
	rs.polygonMode = VK_POLYGON_MODE_FILL;
	rs.cullMode = VK_CULL_MODE_NONE;
	rs.frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE;
	rs.lineWidth = 1.0f;
	VkPipelineMultisampleStateCreateInfo ms{VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO};
	ms.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;
	VkPipelineColorBlendAttachmentState blend{};
	blend.colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT | VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT;
	VkPipelineColorBlendStateCreateInfo cb{VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO};
	cb.attachmentCount = 1;
	cb.pAttachments = &blend;
	VkGraphicsPipelineCreateInfo gp{VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO};
	gp.stageCount = 2;
	gp.pStages = stages;
	gp.pVertexInputState = &vi;
	gp.pInputAssemblyState = &ia;
	gp.pViewportState = &vp;
	gp.pRasterizationState = &rs;
	gp.pMultisampleState = &ms;
	gp.pColorBlendState = &cb;
	gp.layout = layout_;
	gp.renderPass = pass_;
	if (!ok(vkCreateGraphicsPipelines(device_, cache, 1, &gp, nullptr, &pipeline_), "graphics pipeline"))
		return release(), false;
	ready_ = true;
	return true;
}

void Atmosphere::release() {
	ready_ = false;
	if (!device_)
		return;
	vkDeviceWaitIdle(device_);
	if (pipeline_)
		vkDestroyPipeline(device_, pipeline_, nullptr);
	if (layout_)
		vkDestroyPipelineLayout(device_, layout_, nullptr);
	if (vert_)
		vkDestroyShaderModule(device_, vert_, nullptr);
	if (frag_)
		vkDestroyShaderModule(device_, frag_, nullptr);
	if (framebuffer_)
		vkDestroyFramebuffer(device_, framebuffer_, nullptr);
	if (pass_)
		vkDestroyRenderPass(device_, pass_, nullptr);
	if (pool_)
		vkDestroyDescriptorPool(device_, pool_, nullptr);
	if (set_layout_)
		vkDestroyDescriptorSetLayout(device_, set_layout_, nullptr);
	if (sampler_)
		vkDestroySampler(device_, sampler_, nullptr);
	if (target_view_)
		vkDestroyImageView(device_, target_view_, nullptr);
	if (target_)
		vkDestroyImage(device_, target_, nullptr);
	if (target_memory_)
		vkFreeMemory(device_, target_memory_, nullptr);
	if (land_view_)
		vkDestroyImageView(device_, land_view_, nullptr);
	if (land_)
		vkDestroyImage(device_, land_, nullptr);
	if (land_memory_)
		vkFreeMemory(device_, land_memory_, nullptr);
	pipeline_ = VK_NULL_HANDLE;
	layout_ = VK_NULL_HANDLE;
	vert_ = frag_ = VK_NULL_HANDLE;
	framebuffer_ = VK_NULL_HANDLE;
	pass_ = VK_NULL_HANDLE;
	pool_ = VK_NULL_HANDLE;
	set_layout_ = VK_NULL_HANDLE;
	sampler_ = VK_NULL_HANDLE;
	target_view_ = land_view_ = VK_NULL_HANDLE;
	target_ = land_ = VK_NULL_HANDLE;
	target_memory_ = land_memory_ = VK_NULL_HANDLE;
	set_ = VK_NULL_HANDLE;
	device_ = VK_NULL_HANDLE;
}

void Atmosphere::record(VkCommandBuffer cmd, const AtmosphereParams &p) {
	if (!ready_)
		return;
	Push push{};
	push.a[0] = p.time;
	push.a[1] = p.light_x;
	push.a[2] = p.light_y;
	push.a[3] = p.strength;
	push.b[0] = p.shell;
	push.b[1] = p.reduced ? 1.0f : 0.0f;
	push.b[2] = p.drift_x;
	push.b[3] = p.drift_y;
	push.c[0] = static_cast<float>(kWidth);
	push.c[1] = static_cast<float>(kHeight);
	push.d[0] = p.focus_x;
	push.d[1] = p.focus_y;
	push.d[2] = p.focus_w;
	push.d[3] = p.focus_h;
	push.e[0] = p.focus_radius;
	push.e[1] = p.focus_reach;
	push.e[2] = p.bloom;

	VkRenderPassBeginInfo begin{VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO};
	begin.renderPass = pass_;
	begin.framebuffer = framebuffer_;
	begin.renderArea = {{0, 0}, {kWidth, kHeight}};
	vkCmdBeginRenderPass(cmd, &begin, VK_SUBPASS_CONTENTS_INLINE);
	vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline_);
	vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, layout_, 0, 1, &set_, 0, nullptr);
	vkCmdPushConstants(cmd, layout_, VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof push, &push);
	vkCmdDraw(cmd, 3, 1, 0, 0);
	vkCmdEndRenderPass(cmd);
}

} // namespace dm::ui
