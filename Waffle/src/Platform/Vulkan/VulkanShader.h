#pragma once

#include "Waffle/Renderer/Shader.h"
#include "VulkanVertexArray.h"

#ifndef VK_NO_PROTOTYPES
#define VK_NO_PROTOTYPES
#endif
#include <Volk/volk.h>
#include <glm/glm.hpp>
#include <string>
#include <unordered_map>
#include <vector>

namespace Waffle {

	class VulkanShader : public Shader
	{
	public:
		explicit VulkanShader(const std::string& filepath);
		VulkanShader(const std::string& name,
			const std::string& vertexSrc,
			const std::string& fragmentSrc);
		virtual ~VulkanShader();

		// Owns raw Vulkan handles - copying would double-destroy them.
		VulkanShader(const VulkanShader&) = delete;
		VulkanShader& operator=(const VulkanShader&) = delete;

		virtual void Bind()   const override;
		virtual void Unbind() const override;
		virtual bool IsValid() const override { return m_VertModule != VK_NULL_HANDLE && m_FragModule != VK_NULL_HANDLE; }

		// Uniform setters (implemented via push constants)
		virtual void SetInt(const std::string& name, int value) override;
		virtual void SetIntArray(const std::string& name, int* values, uint32_t count) override;
		virtual void SetFloat(const std::string& name, float value) override;
		virtual void SetFloat2(const std::string& name, const glm::vec2 value) override;
		virtual void SetFloat3(const std::string& name, const glm::vec3& value) override;
		virtual void SetFloat4(const std::string& name, const glm::vec4& value) override;
		virtual void SetMat3(const std::string& name, const glm::mat3& value) override;
		virtual void SetMat4(const std::string& name, const glm::mat4& value) override;

		virtual const std::string& GetName() const override { return m_Name; }

		// Vulkan-specific accessors (used by VulkanRendererAPI)
		VkPipelineLayout GetPipelineLayout() const { return m_PipelineLayout; }

		// Returns (creates and caches) a VkPipeline for the given input layout, target formats and fixed state.
		VkPipeline GetOrCreatePipeline(
			const VulkanVertexArray* vertexArray,
			VkPrimitiveTopology topology,
			const std::vector<VkFormat>& colorFormats,
			VkFormat depthFormat,
			int blendMode,
			bool depthTest,
			bool depthWrite,
			VkSampleCountFlagBits sampleCount = VK_SAMPLE_COUNT_1_BIT,
			int cullMode = 0);

		// Flush push constants into the current command buffer (called before draw calls).
		void FlushPushConstants(VkCommandBuffer cmd) const;

		// Update and bind per-shader descriptor sets before draw calls
		void BindAndFlushDescriptors(VkCommandBuffer cmd, uint32_t frameIndex);

		VkDescriptorSetLayout GetDescriptorSetLayout(uint32_t set) const;
		uint32_t GetDescriptorSetLayoutCount() const { return (uint32_t)m_DescriptorSetLayouts.size(); }

	private:
		// Compilation
		void CompileOrGetVulkanSPIRV(const std::unordered_map<uint32_t, std::string>& sources);
		void CreateShaderModules();
		void ReflectAndCreateLayout();
		void Reflect(uint32_t stage, const std::vector<uint32_t>& spirv);

		std::string  ReadFile(const std::string& filepath);
		std::unordered_map<uint32_t, std::string> PreProcess(const std::string& source);

		static const char* GetVulkanCacheDirectory();
		static void        EnsureCacheDirectoryExists();
		static const char* StageToVulkanCacheExtension(uint32_t glStage);

		// Push-constant helpers
		void WritePushConstant(const std::string& name, const void* data, uint32_t size);

		// Pipeline key
		struct PipelineKey
		{
			std::vector<VkVertexInputBindingDescription>   Bindings;
			std::vector<VkVertexInputAttributeDescription> Attributes;
			VkPrimitiveTopology Topology;
			std::vector<VkFormat> ColorFormats;
			VkFormat DepthFormat;
			int BlendMode = 1; // GraphicsPipeline::Desc::BlendMode
			bool DepthTest = true;
			bool DepthWrite = true;
			int CullMode = 0;  // GraphicsPipeline::Desc::CullMode
			VkSampleCountFlagBits SampleCount = VK_SAMPLE_COUNT_1_BIT; // must match the render target's attachments

			bool operator==(const PipelineKey& o) const;
		};
		struct PipelineKeyHash
		{
			size_t operator()(const PipelineKey& k) const;
		};

	private:
		std::string  m_FilePath;
		std::string  m_Name;

		// SPIR-V binaries keyed by GL stage enum (GL_VERTEX_SHADER etc.)
		std::unordered_map<uint32_t, std::vector<uint32_t>> m_SPIRV;

		// Shader modules (vert = 0x8B31, frag = 0x8B30 in GL terms)
		VkShaderModule m_VertModule = VK_NULL_HANDLE;
		VkShaderModule m_FragModule = VK_NULL_HANDLE;

		// Pipeline layout (push constants + descriptor set layouts)
		VkPipelineLayout m_PipelineLayout = VK_NULL_HANDLE;
		std::vector<VkDescriptorSetLayout> m_DescriptorSetLayouts;

		struct ReflectedDescriptor
		{
			uint32_t Set = 0;
			uint32_t Binding = 0;
			VkDescriptorType Type = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
			uint32_t Count = 1;
		};
		std::vector<ReflectedDescriptor> m_ReflectedDescriptors;

		// Push constant info (reflected)
		struct PushConstantMember {
			uint32_t offset;
			uint32_t size;
		};
		std::unordered_map<std::string, PushConstantMember> m_PushConstantMembers;
		uint32_t m_TotalPushConstantSize = 0;
		mutable std::vector<uint8_t> m_PushConstantData; // staging buffer

		// Cached pipelines (lazy, keyed by vertex input + topology)
		std::unordered_map<PipelineKey, VkPipeline, PipelineKeyHash> m_Pipelines;
	};
}