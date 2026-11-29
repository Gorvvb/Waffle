#include "wfpch.h"
#include "OpenGLShader.h"

#include <fstream>
#include <filesystem>

#include <glad/glad.h>
#include <glm/gtc/type_ptr.hpp>

#include <shaderc/shaderc.hpp>

#include <spirv_cross/spirv_cross.hpp>
#include <spirv_cross/spirv_glsl.hpp>

#include "Waffle/Core/Timer.h"
#include "Waffle/Core/VFS.h"

namespace Waffle {

	namespace Utils {

		static GLenum ShaderTypeFromString(const std::string& type)
		{
			if (type == "vertex")
				return GL_VERTEX_SHADER;
			if (type == "fragment" || type == "pixel")
				return GL_FRAGMENT_SHADER;

			WF_CORE_ASSERT(false, "Unknown shader type!");
			return 0;
		}

		static shaderc_shader_kind GLShaderStageToShaderC(GLenum stage)
		{
			switch (stage)
			{
			case GL_VERTEX_SHADER:   return shaderc_glsl_vertex_shader;
			case GL_FRAGMENT_SHADER: return shaderc_glsl_fragment_shader;
			}
			WF_CORE_ASSERT(false);
			return (shaderc_shader_kind)0;
		}

		static const char* GLShaderStageToString(GLenum stage)
		{
			switch (stage)
			{
			case GL_VERTEX_SHADER:   return "GL_VERTEX_SHADER";
			case GL_FRAGMENT_SHADER: return "GL_FRAGMENT_SHADER";
			}
			WF_CORE_ASSERT(false);
			return nullptr;
		}

		static const char* GetCacheDirectory()
		{
			// TODO: make sure the assets directory is valid
			return "assets/cache/shader/opengl";
		}

		static void CreateCacheDirectoryIfNeeded()
		{
			if (VFS::IsMounted())
				return;

			std::string cacheDirectory = GetCacheDirectory();
			if (!std::filesystem::exists(cacheDirectory))
				std::filesystem::create_directories(cacheDirectory);
		}

		static const char* GLShaderStageCachedOpenGLFileExtension(uint32_t stage)
		{
			switch (stage)
			{
			case GL_VERTEX_SHADER:    return ".cached_opengl.vert";
			case GL_FRAGMENT_SHADER:  return ".cached_opengl.frag";
			}
			WF_CORE_ASSERT(false);
			return "";
		}

		static const char* GLShaderStageCachedVulkanFileExtension(uint32_t stage)
		{
			switch (stage)
			{
			case GL_VERTEX_SHADER:    return ".cached_vulkan.vert";
			case GL_FRAGMENT_SHADER:  return ".cached_vulkan.frag";
			}
			WF_CORE_ASSERT(false);
			return "";
		}
	}

	OpenGLShader::OpenGLShader(const std::string& filepath)
		: m_FilePath(filepath), m_RendererID(0)
	{
		WF_PROFILE_FUNCTION();

		Utils::CreateCacheDirectoryIfNeeded();

		std::string source = ReadFile(filepath);
		auto shaderSources = PreProcess(source);

		if (shaderSources.empty())
		{
			WF_CORE_ERROR("OpenGLShader: no #type sections found in '{0}' - shader is invalid.", filepath);
			return;
		}

		{
			Timer timer;
			CompileOrGetVulkanBinaries(shaderSources);
			CompileOrGetOpenGLBinaries();
			CreateProgram();
			WF_CORE_WARN("Shader creation took {0} ms", timer.ElapsedMillis());
		}

		// Extract name from filepath
		auto lastSlash = filepath.find_last_of("/\\");
		lastSlash = lastSlash == std::string::npos ? 0 : lastSlash + 1;
		auto lastDot = filepath.rfind(".");
		auto count = lastDot == std::string::npos ? filepath.size() - lastSlash : lastDot - lastSlash;

		m_Name = filepath.substr(lastSlash, count);
	}

	OpenGLShader::OpenGLShader(const std::string& name, const std::string& vertexSource, const std::string& fragmentSource)
		: m_Name(name), m_RendererID(0)
	{
		WF_PROFILE_FUNCTION();

		std::unordered_map<GLenum, std::string> sources;
		sources[GL_VERTEX_SHADER] = vertexSource;
		sources[GL_FRAGMENT_SHADER] = fragmentSource;
		
		CompileOrGetVulkanBinaries(sources);
		CompileOrGetOpenGLBinaries();
		CreateProgram();
	}

	OpenGLShader::~OpenGLShader()
	{
		WF_PROFILE_FUNCTION();

		glDeleteProgram(m_RendererID);
	}

	std::string OpenGLShader::ReadFile(const std::string& filepath)
	{
		WF_PROFILE_FUNCTION();

		std::string result = VFS::ReadFileAsString(filepath);
		if (result.empty())
		{
			WF_CORE_ERROR("Could not open file '{0}'", filepath);
			WF_CORE_ASSERT(false, "Failed to read shader file.");
		}

		return result;
	}

	std::unordered_map<GLenum, std::string> OpenGLShader::PreProcess(const std::string& source)
	{
		WF_PROFILE_FUNCTION();

	// "#type" only counts at the start of a line - commented-out shader blocks must not corrupt parsing.
	auto findTypeToken = [&source](size_t from) -> size_t
	{
		size_t p = source.find("#type", from);
		while (p != std::string::npos && p > 0 && source[p - 1] != '\n')
			p = source.find("#type", p + 1);
		return p;
	};

	std::unordered_map<GLenum, std::string> shaderSources;

	size_t pos = findTypeToken(0);
	while (pos != std::string::npos)
	{
		size_t eol = source.find_first_of("\r\n", pos);
		WF_CORE_ASSERT(eol != std::string::npos, "Syntax error");
		size_t begin = pos + strlen("#type") + 1;
		std::string type = source.substr(begin, eol - begin);
		WF_CORE_ASSERT(Utils::ShaderTypeFromString(type), "Invalid shader type specified");

		size_t nextLinePos = source.find_first_not_of("\r\n", eol);
		pos = findTypeToken(nextLinePos == std::string::npos ? source.size() : nextLinePos);
		size_t sourceBegin = (nextLinePos == std::string::npos) ? source.size() : nextLinePos;
		size_t sourceLength = (pos == std::string::npos) ? std::string::npos : (pos - sourceBegin);
		shaderSources[Utils::ShaderTypeFromString(type)] = source.substr(sourceBegin, sourceLength);
	}
	return shaderSources;
}

	void OpenGLShader::CompileOrGetVulkanBinaries(const std::unordered_map<GLenum, std::string>& shaderSources)
	{
		WF_PROFILE_FUNCTION();

		shaderc::Compiler compiler;
		shaderc::CompileOptions options;
		options.SetTargetEnvironment(shaderc_target_env_vulkan, shaderc_env_version_vulkan_1_2);
		const bool optimize = true;
		if (optimize)
			options.SetOptimizationLevel(shaderc_optimization_level_performance);

		for (const auto& [name, value] : Shader::GetGlobalDefines())
			options.AddMacroDefinition(name, value);

		std::filesystem::path cacheDirectory = Utils::GetCacheDirectory();

		auto& shaderData = m_VulkanSPIRV;
		shaderData.clear();
		for (auto&& [stage, source] : shaderSources)
		{
			// Only file-backed shaders hit the cache; in-memory shaders share an empty filename and would collide.
			const bool canCache = !m_FilePath.empty();
			std::filesystem::path shaderFilePath = m_FilePath;
			std::filesystem::path cachedPath = canCache
				? cacheDirectory / (shaderFilePath.filename().string() + "." + Shader::GetGlobalDefinesCacheTag() + Utils::GLShaderStageCachedVulkanFileExtension(stage))
				: std::filesystem::path();

			bool isCacheValid = false;
			if (canCache && VFS::Exists(cachedPath))
			{
				if (std::filesystem::exists(cachedPath) && std::filesystem::exists(shaderFilePath))
				{
					if (std::filesystem::last_write_time(cachedPath) >= std::filesystem::last_write_time(shaderFilePath))
						isCacheValid = true;
				}
				else
				{
					isCacheValid = true;
				}
			}

			if (isCacheValid)
			{
				Buffer cacheBuffer = VFS::ReadFile(cachedPath);
				if (cacheBuffer && cacheBuffer.Size > 0)
				{
					auto& data = shaderData[stage];
					data.resize(cacheBuffer.Size / sizeof(uint32_t));
					memcpy(data.data(), cacheBuffer.Data, cacheBuffer.Size);
				}
				else
				{
					isCacheValid = false;
				}
			}

			if (!isCacheValid)
			{
				shaderc::SpvCompilationResult module = compiler.CompileGlslToSpv(source, Utils::GLShaderStageToShaderC(stage), m_FilePath.c_str(), options);
				if (module.GetCompilationStatus() != shaderc_compilation_status_success)
				{
					WF_CORE_ERROR("Vulkan SPIR-V compile failed for '{0}':\n{1}", m_FilePath, module.GetErrorMessage());
					WF_CORE_ASSERT(false, "Shader compilation failure!");
					// Bail out here instead of continuing with empty SPIR-V (which would crash or
					// silently produce a broken program, especially in release where asserts are gone).
					m_CompileFailed = true;
					return;
				}

				shaderData[stage] = std::vector<uint32_t>(module.cbegin(), module.cend());

				if (!VFS::IsMounted() && canCache)
				{
					Utils::CreateCacheDirectoryIfNeeded();
					std::ofstream out(cachedPath, std::ios::out | std::ios::binary);
					if (out.is_open())
					{
						auto& data = shaderData[stage];
						out.write((char*)data.data(), data.size() * sizeof(uint32_t));
						out.flush();
						out.close();
					}
				}
			}
		}

		for (auto&& [stage, data] : shaderData)
			Reflect(stage, data);
	}

	void OpenGLShader::CompileOrGetOpenGLBinaries()
	{
		if (m_CompileFailed)
			return;

		auto& shaderData = m_OpenGLSPIRV;

		shaderc::Compiler compiler;
		shaderc::CompileOptions options;
		options.SetTargetEnvironment(shaderc_target_env_opengl, shaderc_env_version_opengl_4_5);
		const bool optimize = false;
		if (optimize)
			options.SetOptimizationLevel(shaderc_optimization_level_performance);

		for (const auto& [name, value] : Shader::GetGlobalDefines())
			options.AddMacroDefinition(name, value);

		std::filesystem::path cacheDirectory = Utils::GetCacheDirectory();

		shaderData.clear();
		m_OpenGLSourceCode.clear();

		const bool canCache = !m_FilePath.empty();

		for (auto&& [stage, spirv] : m_VulkanSPIRV)
		{
			std::filesystem::path shaderFilePath = m_FilePath;
			std::filesystem::path cachedPath = canCache
				? cacheDirectory / (shaderFilePath.filename().string() + "." + Shader::GetGlobalDefinesCacheTag() + Utils::GLShaderStageCachedOpenGLFileExtension(stage))
				: std::filesystem::path();

			bool isCacheValid = false;
			if (canCache && VFS::Exists(cachedPath))
			{
				if (std::filesystem::exists(cachedPath) && std::filesystem::exists(shaderFilePath))
				{
					if (std::filesystem::last_write_time(cachedPath) >= std::filesystem::last_write_time(shaderFilePath))
						isCacheValid = true;
				}
				else
				{
					isCacheValid = true;
				}
			}

			if (isCacheValid)
			{
				Buffer cacheBuffer = VFS::ReadFile(cachedPath);
				if (cacheBuffer && cacheBuffer.Size > 0)
				{
					auto& data = shaderData[stage];
					data.resize(cacheBuffer.Size / sizeof(uint32_t));
					memcpy(data.data(), cacheBuffer.Data, cacheBuffer.Size);
				}
				else
				{
					isCacheValid = false;
				}
			}

			if (!isCacheValid)
			{
				spirv_cross::CompilerGLSL glslCompiler(spirv);
				m_OpenGLSourceCode[stage] = glslCompiler.compile();
				auto& source = m_OpenGLSourceCode[stage];

				// Use the OpenGL-target options - default Vulkan semantics diverge obscurely as feature sets differ.
				shaderc::SpvCompilationResult module = compiler.CompileGlslToSpv(source, Utils::GLShaderStageToShaderC(stage), m_FilePath.c_str(), options);
				if (module.GetCompilationStatus() != shaderc_compilation_status_success)
				{
					WF_CORE_ERROR("OpenGL SPIR-V compile failed for '{0}':\n{1}", m_FilePath, module.GetErrorMessage());
					WF_CORE_ASSERT(false, "Shader compilation failure!");
					m_CompileFailed = true;
					return;
				}

				shaderData[stage] = std::vector<uint32_t>(module.cbegin(), module.cend());

				if (!VFS::IsMounted() && canCache)
				{
					Utils::CreateCacheDirectoryIfNeeded();
					std::ofstream out(cachedPath, std::ios::out | std::ios::binary);
					if (out.is_open())
					{
						auto& data = shaderData[stage];
						out.write((char*)data.data(), data.size() * sizeof(uint32_t));
						out.flush();
						out.close();
					}
				}
			}
		}
	}

	void OpenGLShader::CreateProgram()
	{
		if (m_CompileFailed)
			return; // IsValid() stays false - ShaderLibrary keeps the last working version

		GLuint program = glCreateProgram();

		std::vector<GLuint> shaderIDs;
		for (auto&& [stage, spirv] : m_OpenGLSPIRV)
		{
			GLuint shaderID = shaderIDs.emplace_back(glCreateShader(stage));
			glShaderBinary(1, &shaderID, GL_SHADER_BINARY_FORMAT_SPIR_V, spirv.data(), static_cast<GLsizei>(spirv.size() * sizeof(uint32_t)));
			glSpecializeShader(shaderID, "main", 0, nullptr, nullptr);
			glAttachShader(program, shaderID);
		}

		glLinkProgram(program);

		GLint isLinked;
		glGetProgramiv(program, GL_LINK_STATUS, &isLinked);
		if (isLinked == GL_FALSE)
		{
			GLint maxLength;
			glGetProgramiv(program, GL_INFO_LOG_LENGTH, &maxLength);

			std::vector<GLchar> infoLog(maxLength);
			glGetProgramInfoLog(program, maxLength, &maxLength, infoLog.data());
			WF_CORE_ERROR("Shader linking failed ({0}):\n{1}", m_FilePath, infoLog.data());

			for (auto id : shaderIDs)
			{
				glDetachShader(program, id);
				glDeleteShader(id);
			}
			glDeleteProgram(program);
			m_RendererID = 0;
			return;
		}

		for (auto id : shaderIDs)
		{
			glDetachShader(program, id);
			glDeleteShader(id);
		}

		m_RendererID = program;
	}

	void OpenGLShader::Reflect(GLenum stage, const std::vector<uint32_t>& shaderData)
	{
		try {
			spirv_cross::Compiler compiler(shaderData);
			spirv_cross::ShaderResources resources = compiler.get_shader_resources();

			WF_CORE_TRACE("OpenGLShader::Reflect - {0} {1}", Utils::GLShaderStageToString(stage), m_FilePath);
			WF_CORE_TRACE("    {0} uniform buffers", resources.uniform_buffers.size());
			WF_CORE_TRACE("    {0} resources", resources.sampled_images.size());

			WF_CORE_TRACE("Uniform buffers:");
			for (const auto& resource : resources.uniform_buffers)
			{
				const auto& bufferType = compiler.get_type(resource.base_type_id);
				size_t bufferSize = static_cast<uint32_t>(compiler.get_declared_struct_size(bufferType));
				uint32_t binding = compiler.get_decoration(resource.id, spv::DecorationBinding);
				int memberCount = static_cast<int>(bufferType.member_types.size());

				WF_CORE_TRACE("  {0}", resource.name);
				WF_CORE_TRACE("    Size = {0}", bufferSize);
				WF_CORE_TRACE("    Binding = {0}", binding);
				WF_CORE_TRACE("    Members = {0}", memberCount);
			}
		}
		catch (const spirv_cross::CompilerError& e) {
			WF_CORE_ERROR("SPIRV-Cross CompilerError: {0}", e.what());
		}
		catch (const std::exception& e) {
			WF_CORE_ERROR("Standard exception: {0}", e.what());
		}
		catch (...) {
			WF_CORE_ERROR("Unknown exception caught.");
		}
	}

	void OpenGLShader::Bind() const
	{
		WF_PROFILE_FUNCTION();

		glUseProgram(m_RendererID);
	}

	void OpenGLShader::Unbind() const
	{
		glUseProgram(0);
	}

	void OpenGLShader::SetInt(const std::string& name, int value)
	{
		WF_PROFILE_FUNCTION();

		UploadUniformInt(name, value);
	}

	void OpenGLShader::SetIntArray(const std::string& name, int* values, uint32_t count)
	{
		WF_PROFILE_FUNCTION();

		UploadUniformIntArray(name, values, count);
	}

	void OpenGLShader::SetFloat(const std::string& name, float value)
	{
		WF_PROFILE_FUNCTION();

		UploadUniformFloat(name, value);
	}

	void OpenGLShader::SetFloat2(const std::string& name, const glm::vec2 value)
	{
		WF_PROFILE_FUNCTION();

		UploadUniformFloat2(name, value);
	}

	void OpenGLShader::SetFloat3(const std::string& name, const glm::vec3& value)
	{
		WF_PROFILE_FUNCTION();

		UploadUniformFloat3(name, value);
	}

	void OpenGLShader::SetFloat4(const std::string& name, const glm::vec4& value)
	{
		WF_PROFILE_FUNCTION();

		UploadUniformFloat4(name, value);
	}

	void OpenGLShader::SetMat3(const std::string& name, const glm::mat3& value)
	{
		WF_PROFILE_FUNCTION();

		UploadUniformMat3(name, value);
	}

	void OpenGLShader::SetMat4(const std::string& name, const glm::mat4& value)
	{
		WF_PROFILE_FUNCTION();

		UploadUniformMat4(name, value);
	}

	// Memoized lookup - the program is immutable once linked, and glGetUniformLocation is a slow string query.
	GLint OpenGLShader::GetUniformLocation(const std::string& name) const
	{
		auto it = m_UniformLocationCache.find(name);
		if (it != m_UniformLocationCache.end())
			return it->second;

		GLint location = glGetUniformLocation(m_RendererID, name.c_str());
		m_UniformLocationCache[name] = location;
		return location;
	}

	void OpenGLShader::UploadUniformInt(const std::string& name, int value)
	{
		GLint location = GetUniformLocation(name);
		glProgramUniform1i(m_RendererID, location, value);
	}

	void OpenGLShader::UploadUniformIntArray(const std::string& name, int* values, uint32_t count)
	{
		GLint location = GetUniformLocation(name);
		glProgramUniform1iv(m_RendererID, location, count, values);
	}

	void OpenGLShader::UploadUniformFloat(const std::string& name, const float value)
	{
		GLint location = GetUniformLocation(name);
		glProgramUniform1f(m_RendererID, location, value);
	}

	void OpenGLShader::UploadUniformFloat2(const std::string& name, const glm::vec2& values)
	{
		GLint location = GetUniformLocation(name);
		glProgramUniform2f(m_RendererID, location, values.x, values.y);
	}

	void OpenGLShader::UploadUniformFloat3(const std::string& name, const glm::vec3& values)
	{
		GLint location = GetUniformLocation(name);
		glProgramUniform3f(m_RendererID, location, values.x, values.y, values.z);
	}

	void OpenGLShader::UploadUniformFloat4(const std::string& name, const glm::vec4& values)
	{
		GLint location = GetUniformLocation(name);
		glProgramUniform4f(m_RendererID, location, values.x, values.y, values.z, values.w);
	}

	void OpenGLShader::UploadUniformMat3(const std::string& name, const glm::mat3& matrix)
	{
		GLint location = GetUniformLocation(name);
		glProgramUniformMatrix3fv(m_RendererID, location, 1, GL_FALSE, glm::value_ptr(matrix));
	}

	void OpenGLShader::UploadUniformMat4(const std::string& name, const glm::mat4& matrix)
	{
		GLint location = GetUniformLocation(name);
		glProgramUniformMatrix4fv(m_RendererID, location, 1, GL_FALSE, glm::value_ptr(matrix));
	}
}