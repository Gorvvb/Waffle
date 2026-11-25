#pragma once

#include "Waffle/Core/PlatformDetection.h"

//#include "Waffle/Core/Log.h"
#include "Waffle/Core/Assert.h"

#include <memory>

#ifdef WF_DEBUG
	#if defined(WF_PLATFORM_WINDOWS)
		#ifndef WF_DEBUGBREAK
			// Tests override this to a no-op so engine asserts log instead of breaking the run.
			#define WF_DEBUGBREAK() __debugbreak()
		#endif
	#elif defined(WF_PLATFORM_LINUX)
		#include <signal.h>
		#ifndef WF_DEBUGBREAK
			// Tests override this to a no-op so engine asserts log instead of breaking the run.
			#define WF_DEBUGBREAK() raise(SIGTRAP)
		#endif
	#else
		#error "Platform doesn't support debugbreak yet!"
	#endif
	#define WF_ENABLE_ASSERTS
#else
	#define WF_DEBUGBREAK()
#endif

#define WF_EXPAND_MACRO(x) x
#define WF_STRINGIFY_MACRO(x) #x

#define BIT(x) (1 << x)

#define WF_BIND_EVENT_FN(fn) [this](auto&&... args) -> decltype(auto) { return this->fn(std::forward<decltype(args)>(args)...); }

#ifdef WF_PLATFORM_WINDOWS
	#define WF_FORCE_INLINE __forceinline
#else
	#define WF_FORCE_INLINE inline __attribute__((always_inline))
#endif

#include "Waffle/Core/Ref.h"

namespace Waffle {

	template<typename T>
	using Scope = std::unique_ptr<T>;
	template<typename T, typename ... Args>
	[[nodiscard]] WF_FORCE_INLINE constexpr Scope<T> CreateScope(Args&& ... args)
	{
		return std::make_unique<T>(std::forward<Args>(args)...);
	}

	template<typename T, typename ... Args>
	[[nodiscard]] WF_FORCE_INLINE constexpr Ref<T> CreateRef(Args&& ... args)
	{
		return Ref<T>::Create(std::forward<Args>(args)...);
	}
}