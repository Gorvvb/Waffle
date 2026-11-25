#pragma once

#include "Waffle/Core/Base.h"
#include "Waffle/Core/Application.h"
#include "Waffle/Core/FatalSignal.h"

#if defined(WF_PLATFORM_WINDOWS) || defined(WF_PLATFORM_LINUX)

extern Waffle::Application* Waffle::CreateApplication(ApplicationCommandLineArgs args);

int main(int argc, char** argv)
{
	// Crashes print to stderr and exit instead of popping WER/debugger dialogs (the handler is otherwise dead code).
	Waffle::FatalSignal::Install();

	Waffle::Log::Init();

	WF_PROFILE_BEGIN_SESSION("Startup", "WaffleProfile-Startup.json");
	auto app = Waffle::CreateApplication({ argc, argv });
	WF_PROFILE_END_SESSION();
	WF_PROFILE_BEGIN_SESSION("Startup", "WaffleProfile-Runtime.json");
	app->Run();
	WF_PROFILE_END_SESSION();
	WF_PROFILE_BEGIN_SESSION("Shutdown", "WaffleProfile-Shutdown.json");
	delete app;
	WF_PROFILE_END_SESSION();
}
#endif