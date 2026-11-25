#include "wfpch.h"
#include "RendererAPI.h"

#ifdef WF_PLATFORM_LINUX
#include <strings.h> // strcasecmp
#endif

namespace Waffle {

	namespace {
		// Case-insensitive C string compare; MSVC names it _stricmp, glibc strcasecmp.
		bool EqualsNoCase(const char* a, const char* b)
		{
		#ifdef WF_PLATFORM_WINDOWS
			return _stricmp(a, b) == 0;
		#else
			return strcasecmp(a, b) == 0;
		#endif
		}

		// Initial backend
		RendererAPI::API SelectInitialAPI()
		{
			const char* env = std::getenv("WAFFLE_BACKEND");
			if (env && *env)
			{
				if (std::strcmp(env, "OpenGL") == 0 || EqualsNoCase(env, "opengl"))
					return RendererAPI::API::OpenGL;
				if (std::strcmp(env, "Vulkan") == 0 || EqualsNoCase(env, "vulkan"))
					return RendererAPI::API::Vulkan;
			}
			return RendererAPI::API::OpenGL;
		}
	}

	RendererAPI::API RendererAPI::s_API = SelectInitialAPI();

	void RendererAPI::SetAPI(API api) { s_API = api; }
}