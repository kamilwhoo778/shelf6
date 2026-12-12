#include "mark3d.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>

namespace dm::ui {

namespace {
#include "mark_frag.inc"
#include "mark_vert.inc"

struct Push {
	float view_proj[16];
	float eye[4];
	float params[4];
	float amber[4];
};
static_assert(sizeof(Push) == 112, "push constants must fit the 128 bytes every device has");

// ---- a camera in 20 lines: column-major, Vulkan clip space (y down, depth 0..1) ----

void multiply(const float *a, const float *b, float *out) {
	float r[16];
	for (int c = 0; c < 4; c++)
		for (int row = 0; row < 4; row++) {
			float s = 0.0f;
			for (int k = 0; k < 4; k++)
				s += a[k * 4 + row] * b[c * 4 + k];
			r[c * 4 + row] = s;
		}
	std::memcpy(out, r, sizeof r);
}

void perspective(float fovy, float aspect, float zn, float zf, float *m) {
	const float f = 1.0f / std::tan(fovy * 0.5f);
	std::memset(m, 0, 16 * sizeof(float));
	m[0] = f / aspect;
	m[5] = -f; // Vulkan's y points down
	m[10] = zf / (zn - zf);
	m[11] = -1.0f;
	m[14] = zn * zf / (zn - zf);
}

void look_at(const float *eye, const float *target, const float *up, float *m) {
	float f[3] = {target[0] - eye[0], target[1] - eye[1], target[2] - eye[2]};
	float fl = std::sqrt(f[0] * f[0] + f[1] * f[1] + f[2] * f[2]);
	for (float &v : f)
		v /= fl;
	float s[3] = {f[1] * up[2] - f[2] * up[1], f[2] * up[0] - f[0] * up[2], f[0] * up[1] - f[1] * up[0]};
	float sl = std::sqrt(s[0] * s[0] + s[1] * s[1] + s[2] * s[2]);
	for (float &v : s)
		v /= sl;
	const float u[3] = {s[1] * f[2] - s[2] * f[1], s[2] * f[0] - s[0] * f[2], s[0] * f[1] - s[1] * f[0]};
	std::memset(m, 0, 16 * sizeof(float));
	m[0] = s[0]; m[4] = s[1]; m[8] = s[2];
	m[1] = u[0]; m[5] = u[1]; m[9] = u[2];
	m[2] = -f[0]; m[6] = -f[1]; m[10] = -f[2];
	m[12] = -(s[0] * eye[0] + s[1] * eye[1] + s[2] * eye[2]);
	m[13] = -(u[0] * eye[0] + u[1] * eye[1] + u[2] * eye[2]);
	m[14] = f[0] * eye[0] + f[1] * eye[1] + f[2] * eye[2];
	m[15] = 1.0f;
}

bool ok(VkResult r, const char *what) {
	if (r == VK_SUCCESS)
		return true;
	std::fprintf(stderr, "Mark3D: %s failed (%d)\n", what, static_cast<int>(r));
	return false;
}

} // namespace

uint32_t Mark3D::memory_type(uint32_t bits, VkMemoryPropertyFlags wanted) const {
	for (uint32_t i = 0; i < memory_.memoryTypeCount; i++)
		if ((bits & (1u << i)) && (memory_.memoryTypes[i].propertyFlags & wanted) == wanted)
			return i;
	return UINT32_MAX;
}

bool Mark3D::make_buffer(Buffer &b, VkDeviceSize size, VkBufferUsageFlags usage) {
	VkBufferCreateInfo info{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
	info.size = size;
	info.usage = usage;
	info.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
	if (!ok(vkCreateBuffer(device_, &info, nullptr, &b.buffer), "vkCreateBuffer"))
		return false;
	VkMemoryRequirements req;
	vkGetBufferMemoryRequirements(device_, b.buffer, &req);
	VkMemoryAllocateInfo alloc{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
	alloc.allocationSize = req.size;
	alloc.memoryTypeIndex = memory_type(req.memoryTypeBits, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
	if (alloc.memoryTypeIndex == UINT32_MAX)
		return false;
	if (!ok(vkAllocateMemory(device_, &alloc, nullptr, &b.memory), "vkAllocateMemory"))
		return false;
	vkBindBufferMemory(device_, b.buffer, b.memory, 0);
	b.size = size;
	return ok(vkMapMemory(device_, b.memory, 0, size, 0, &b.mapped), "vkMapMemory");
}

bool Mark3D::make_image(Image &img, VkFormat format, VkImageUsageFlags usage, VkSampleCountFlagBits samples, VkImageAspectFlags aspect) {
	VkImageCreateInfo info{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
	info.imageType = VK_IMAGE_TYPE_2D;
	info.format = format;
	info.extent = {kSize, kSize, 1};
	info.mipLevels = 1;
	info.arrayLayers = 1;
	info.samples = samples;
	info.tiling = VK_IMAGE_TILING_OPTIMAL;
	info.usage = usage;
	info.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
	info.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
	if (!ok(vkCreateImage(device_, &info, nullptr, &img.image), "vkCreateImage"))
		return false;
	VkMemoryRequirements req;
	vkGetImageMemoryRequirements(device_, img.image, &req);
	VkMemoryAllocateInfo alloc{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
	alloc.allocationSize = req.size;
	alloc.memoryTypeIndex = memory_type(req.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
	if (alloc.memoryTypeIndex == UINT32_MAX)
		alloc.memoryTypeIndex = memory_type(req.memoryTypeBits, 0);
	if (!ok(vkAllocateMemory(device_, &alloc, nullptr, &img.memory), "vkAllocateMemory"))
		return false;
	vkBindImageMemory(device_, img.image, img.memory, 0);
	VkImageViewCreateInfo view{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
	view.image = img.image;
	view.viewType = VK_IMAGE_VIEW_TYPE_2D;
	view.format = format;
	view.subresourceRange = {aspect, 0, 1, 0, 1};
	return ok(vkCreateImageView(device_, &view, nullptr, &img.view), "vkCreateImageView");
}

void Mark3D::destroy(Buffer &b) {
	if (b.mapped)
		vkUnmapMemory(device_, b.memory);
	if (b.buffer)
		vkDestroyBuffer(device_, b.buffer, nullptr);
	if (b.memory)
		vkFreeMemory(device_, b.memory, nullptr);
	b = Buffer{};
}

void Mark3D::destroy(Image &i) {
	if (i.view)
		vkDestroyImageView(device_, i.view, nullptr);
	if (i.image)
		vkDestroyImage(device_, i.image, nullptr);
	if (i.memory)
		vkFreeMemory(device_, i.memory, nullptr);
	i = Image{};
}

bool Mark3D::init(VkPhysicalDevice physical, VkDevice device, VkPipelineCache cache, uint32_t frames) {
	release();
	physical_ = physical;
	device_ = device;
	vkGetPhysicalDeviceMemoryProperties(physical_, &memory_);
	// A depth format without stencil that this device can render to
	for (VkFormat f : {VK_FORMAT_D32_SFLOAT, VK_FORMAT_D16_UNORM}) {
		VkFormatProperties fp;
		vkGetPhysicalDeviceFormatProperties(physical_, f, &fp);
		if (fp.optimalTilingFeatures & VK_FORMAT_FEATURE_DEPTH_STENCIL_ATTACHMENT_BIT) {
			depth_format_ = f;
			break;
		}
	}
	if (depth_format_ == VK_FORMAT_UNDEFINED) {
		std::fprintf(stderr, "Mark3D: no depth format\n");
		return release(), false;
	}

	// 4x multisampling where colour and depth both allow it
	VkPhysicalDeviceProperties props;
	vkGetPhysicalDeviceProperties(physical_, &props);
	const VkSampleCountFlags both = props.limits.framebufferColorSampleCounts & props.limits.framebufferDepthSampleCounts;
	samples_ = (both & VK_SAMPLE_COUNT_4_BIT) ? VK_SAMPLE_COUNT_4_BIT : VK_SAMPLE_COUNT_1_BIT;
	const bool msaa = samples_ != VK_SAMPLE_COUNT_1_BIT;
	const VkFormat colour_format = VK_FORMAT_R8G8B8A8_UNORM;
	const VkImageAspectFlags depth_aspect = VK_IMAGE_ASPECT_DEPTH_BIT;

	if (msaa && !make_image(msaa_color_, colour_format, VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSIENT_ATTACHMENT_BIT, samples_, VK_IMAGE_ASPECT_COLOR_BIT))
		return release(), false;
	if (!make_image(msaa_depth_, depth_format_, VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSIENT_ATTACHMENT_BIT, samples_, depth_aspect))
		return release(), false;
	if (!make_image(resolve_, colour_format, VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT, VK_SAMPLE_COUNT_1_BIT, VK_IMAGE_ASPECT_COLOR_BIT))
		return release(), false;
	resolve_view_ = resolve_.view;

	// The pass: multisampled colour and depth are cleared and thrown away; the resolve target ends up
	// readable by the kit's shaders. The dependencies order this frame's pass after the last frame's
	// reads of the same image and before this frame's.
	VkAttachmentDescription att[3]{};
	uint32_t n = 0;
	VkAttachmentReference colour_ref{}, depth_ref{}, resolve_ref{};
	att[n].format = colour_format;
	att[n].samples = samples_;
	att[n].loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
	att[n].storeOp = msaa ? VK_ATTACHMENT_STORE_OP_DONT_CARE : VK_ATTACHMENT_STORE_OP_STORE;
	att[n].stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
	att[n].stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
	att[n].initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
	att[n].finalLayout = msaa ? VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL : VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
	colour_ref = {n++, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL};
	att[n].format = depth_format_;
	att[n].samples = samples_;
	att[n].loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
	att[n].storeOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
	att[n].stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
	att[n].stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
	att[n].initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
	att[n].finalLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
	depth_ref = {n++, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL};
	if (msaa) {
		att[n].format = colour_format;
		att[n].samples = VK_SAMPLE_COUNT_1_BIT;
		att[n].loadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
		att[n].storeOp = VK_ATTACHMENT_STORE_OP_STORE;
		att[n].stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
	att[n].stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
		att[n].initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
		att[n].finalLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
		resolve_ref = {n++, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL};
	}
	VkSubpassDescription sub{};
	sub.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
	sub.colorAttachmentCount = 1;
	sub.pColorAttachments = &colour_ref;
	sub.pDepthStencilAttachment = &depth_ref;
	sub.pResolveAttachments = msaa ? &resolve_ref : nullptr;
	VkSubpassDependency deps[2]{};
	deps[0].srcSubpass = VK_SUBPASS_EXTERNAL;
	deps[0].dstSubpass = 0;
	deps[0].srcStageMask = VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT | VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT;
	deps[0].dstStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT | VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT;
	deps[0].srcAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
	deps[0].dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
	deps[1].srcSubpass = 0;
	deps[1].dstSubpass = VK_SUBPASS_EXTERNAL;
	deps[1].srcStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
	deps[1].dstStageMask = VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT;
	deps[1].srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
	deps[1].dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
	VkRenderPassCreateInfo rp{VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO};
	rp.attachmentCount = n;
	rp.pAttachments = att;
	rp.subpassCount = 1;
	rp.pSubpasses = &sub;
	rp.dependencyCount = 2;
	rp.pDependencies = deps;
	if (!ok(vkCreateRenderPass(device_, &rp, nullptr, &pass_), "vkCreateRenderPass"))
		return release(), false;

	VkImageView views[3];
	uint32_t v = 0;
	if (msaa) {
		views[v++] = msaa_color_.view;
		views[v++] = msaa_depth_.view;
		views[v++] = resolve_.view;
	} else {
		views[v++] = resolve_.view;
		views[v++] = msaa_depth_.view;
	}
	VkFramebufferCreateInfo fb{VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO};
	fb.renderPass = pass_;
	fb.attachmentCount = v;
	fb.pAttachments = views;
	fb.width = fb.height = kSize;
	fb.layers = 1;
	if (!ok(vkCreateFramebuffer(device_, &fb, nullptr, &framebuffer_), "vkCreateFramebuffer"))
		return release(), false;

	// Shaders and the pipeline
	VkShaderModuleCreateInfo sm{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
	sm.codeSize = sizeof dm_mark_vert_spv;
	sm.pCode = dm_mark_vert_spv;
	if (!ok(vkCreateShaderModule(device_, &sm, nullptr, &vert_), "vertex shader"))
		return release(), false;
	sm.codeSize = sizeof dm_mark_frag_spv;
	sm.pCode = dm_mark_frag_spv;
	if (!ok(vkCreateShaderModule(device_, &sm, nullptr, &frag_), "fragment shader"))
		return release(), false;

	VkPushConstantRange push{VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(Push)};
	VkPipelineLayoutCreateInfo pl{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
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
	VkVertexInputBindingDescription binding{0, sizeof(mark::Vertex), VK_VERTEX_INPUT_RATE_VERTEX};
	VkVertexInputAttributeDescription attrs[4] = {
	    {0, 0, VK_FORMAT_R32G32B32_SFLOAT, 0},
	    {1, 0, VK_FORMAT_R32G32B32_SFLOAT, 12},
	    {2, 0, VK_FORMAT_R32G32_SFLOAT, 24},
	    {3, 0, VK_FORMAT_R32G32_SFLOAT, 32},
	};
	VkPipelineVertexInputStateCreateInfo vi{VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
	vi.vertexBindingDescriptionCount = 1;
	vi.pVertexBindingDescriptions = &binding;
	vi.vertexAttributeDescriptionCount = 4;
	vi.pVertexAttributeDescriptions = attrs;
	VkPipelineInputAssemblyStateCreateInfo ia{VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO};
	ia.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
	VkViewport viewport{0, 0, static_cast<float>(kSize), static_cast<float>(kSize), 0.0f, 1.0f};
	VkRect2D scissor{{0, 0}, {kSize, kSize}};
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
	ms.rasterizationSamples = samples_;
	VkPipelineDepthStencilStateCreateInfo ds{VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO};
	ds.depthTestEnable = VK_TRUE;
	ds.depthWriteEnable = VK_TRUE;
	ds.depthCompareOp = VK_COMPARE_OP_LESS;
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
	gp.pDepthStencilState = &ds;
	gp.pColorBlendState = &cb;
	gp.layout = layout_;
	gp.renderPass = pass_;
	if (!ok(vkCreateGraphicsPipelines(device_, cache, 1, &gp, nullptr, &pipeline_), "graphics pipeline"))
		return release(), false;

	// Geometry: one index buffer for all four meshes, one vertex buffer per frame in flight
	const mark::Model &model = mark::model();
	std::vector<uint32_t> indices;
	uint32_t base = 0;
	auto add = [&](const mark::Mesh &mesh) {
		for (uint32_t i : mesh.indices)
			indices.push_back(base + i);
		base += static_cast<uint32_t>(mesh.vertices.size());
	};
	add(model.body);
	body_vertices_ = base;
	for (const mark::Mesh &s : model.strands)
		add(s);
	vertex_count_ = base;
	index_count_ = static_cast<uint32_t>(indices.size());
	if (!make_buffer(indices_, indices.size() * sizeof(uint32_t), VK_BUFFER_USAGE_INDEX_BUFFER_BIT))
		return release(), false;
	std::memcpy(indices_.mapped, indices.data(), indices.size() * sizeof(uint32_t));
	vertices_.resize(std::max<uint32_t>(frames, 1));
	for (Buffer &b : vertices_) {
		if (!make_buffer(b, static_cast<VkDeviceSize>(vertex_count_) * sizeof(mark::Vertex), VK_BUFFER_USAGE_VERTEX_BUFFER_BIT))
			return release(), false;
		std::memcpy(b.mapped, model.body.vertices.data(), model.body.vertices.size() * sizeof(mark::Vertex));
	}
	ready_ = true;
	return true;
}

void Mark3D::release() {
	ready_ = false;
	if (!device_)
		return;
	vkDeviceWaitIdle(device_);
	for (Buffer &b : vertices_)
		destroy(b);
	vertices_.clear();
	destroy(indices_);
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
	destroy(resolve_);
	destroy(msaa_depth_);
	destroy(msaa_color_);
	pipeline_ = VK_NULL_HANDLE;
	layout_ = VK_NULL_HANDLE;
	vert_ = frag_ = VK_NULL_HANDLE;
	framebuffer_ = VK_NULL_HANDLE;
	pass_ = VK_NULL_HANDLE;
	resolve_view_ = VK_NULL_HANDLE;
	device_ = VK_NULL_HANDLE;
}

void Mark3D::record(VkCommandBuffer cmd, uint32_t frame, const mark::MarkAnim &anim) {
	if (!ready_)
		return;
	const mark::Model &model = mark::model();
	Buffer &vb = vertices_[frame % vertices_.size()];
	mark::Vertex *out = static_cast<mark::Vertex *>(vb.mapped) + body_vertices_;
	const mark::Pose pose = anim.pose();
	for (int i = 0; i < 3; i++) {
		pose_strand(model, i, pose, out);
		out += model.strands[static_cast<size_t>(i)].vertices.size();
	}

	// the camera turns about the mark: a slow sway, so its depth reads
	const float yaw = anim.yaw(), elevation = 0.10f, distance = 5.6f;
	const float eye[3] = {distance * std::sin(yaw) * std::cos(elevation), distance * std::sin(elevation), distance * std::cos(yaw) * std::cos(elevation)};
	const float target[3] = {0.0f, 0.0f, 0.0f}, up[3] = {0.0f, 1.0f, 0.0f};
	float view[16], proj[16];
	look_at(eye, target, up, view);
	perspective(0.46f, 1.0f, 1.0f, 12.0f, proj);
	Push push{};
	multiply(proj, view, push.view_proj);
	push.eye[0] = eye[0];
	push.eye[1] = eye[1];
	push.eye[2] = eye[2];
	push.params[0] = anim.time();
	push.params[1] = anim.glow();
	push.params[2] = anim.state() == mark::MarkState::Orbiting || anim.state() == mark::MarkState::Converging ? 1.0f : 0.0f;
	push.amber[0] = 0.10f;
	push.amber[1] = 0.0f;
	push.amber[2] = 0.55f;
	push.amber[3] = 0.25f + 0.85f * anim.glow();

	VkClearValue clears[3]{};
	clears[0].color = {{0.0f, 0.0f, 0.0f, 0.0f}};
	clears[1].depthStencil = {1.0f, 0};
	VkRenderPassBeginInfo begin{VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO};
	begin.renderPass = pass_;
	begin.framebuffer = framebuffer_;
	begin.renderArea = {{0, 0}, {kSize, kSize}};
	begin.clearValueCount = 3;
	begin.pClearValues = clears;
	vkCmdBeginRenderPass(cmd, &begin, VK_SUBPASS_CONTENTS_INLINE);
	vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline_);
	vkCmdPushConstants(cmd, layout_, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof push, &push);
	const VkDeviceSize offset = 0;
	vkCmdBindVertexBuffers(cmd, 0, 1, &vb.buffer, &offset);
	vkCmdBindIndexBuffer(cmd, indices_.buffer, 0, VK_INDEX_TYPE_UINT32);
	vkCmdDrawIndexed(cmd, index_count_, 1, 0, 0, 0);
	vkCmdEndRenderPass(cmd);
}

} // namespace dm::ui
