// Copyright (c) 2023 RockmanZuyi
// Copyright (c) 2025-2026 Giovanni Muzio (Kesson)
// SPDX-License-Identifier: MIT
// Spout plugin for Unreal Engine 5 - https://github.com/kessoning/Spout-UE5

/**
 * Wires the module lifecycle to Spout resource startup/shutdown, delegating teardown to
 * the Blueprint function library's global shutdown path.
 */
#include "SpoutModule.h"

FString FSpoutModule::GetBuildSourceIdentity()
{
	return UTF8_TO_TCHAR(SPOUT_BUILD_SOURCE_ID);
}
#include "SpoutAsyncSend.h"
#include "SpoutBPFunctionLibrary.h"
#include "SpoutFrameSync.h"

#include "CoreGlobals.h"
#include "Interfaces/IPluginManager.h"
#include "Misc/Paths.h"
#include "HAL/FileManager.h"
#include "HAL/PlatformProcess.h"
#include "Widgets/SWidget.h"

namespace
{
	/** Registered by the plugin's editor module (FSpoutModule::SetLevelViewportProvider); game thread only. */
	TFunction<TSharedPtr<SWidget>(bool&)> GLevelViewportProvider;
}

void FSpoutModule::SetLevelViewportProvider(TFunction<TSharedPtr<SWidget>(bool& bOutRealtime)> Provider)
{
	check(IsInGameThread());
	GLevelViewportProvider = MoveTemp(Provider);
}

TSharedPtr<SWidget> FSpoutModule::GetLevelViewport(bool& bOutRealtime)
{
	check(IsInGameThread());
	bOutRealtime = false;
	return GLevelViewportProvider ? GLevelViewportProvider(bOutRealtime) : nullptr;
}

#if SPOUT_WITH_TESTS
namespace SpoutModuleTestHooks
{
	/** Tests only: replaces the level viewport provider and returns the previous one, to be put back afterwards. */
	TFunction<TSharedPtr<SWidget>(bool&)> ExchangeLevelViewportProvider(TFunction<TSharedPtr<SWidget>(bool&)> Provider)
	{
		check(IsInGameThread());
		TFunction<TSharedPtr<SWidget>(bool&)> Previous = MoveTemp(GLevelViewportProvider);
		GLevelViewportProvider = MoveTemp(Provider);
		return Previous;
	}
}
#endif

DEFINE_LOG_CATEGORY(LogSpoutPlugin);

#define LOCTEXT_NAMESPACE "FSpoutModule"

void* FSpoutModule::SpoutDllHandle = nullptr;

#if PLATFORM_WINDOWS
namespace
{
	// One-shot startup load: explicitly bring Spout.dll into the process by full path.
	// Spout symbols are delay-loaded (PublicDelayLoadDLLs), so nothing resolves the DLL
	// until the first Spout call on tick — and the OS delay-load resolver uses the host
	// exe's search order, which does NOT include the plugin's own Binaries/Win64. Loading
	// the DLL here by full path puts it in the process so the later delay-load thunk binds
	// by name instead of raising 0xC06D007E (ERROR_MOD_NOT_FOUND). Returns the handle, or
	// nullptr if the DLL is missing/failed to load (Spout then stays disabled, no crash).
	// Runs only at module startup — never per frame.
	void* LoadSpoutRuntime()
	{
		TArray<FString> CandidatePaths;

		const TSharedPtr<IPlugin> Plugin = IPluginManager::Get().FindPlugin(TEXT("SpoutPlugin"));
		if (Plugin.IsValid())
		{
			const FString BaseDir = FPaths::ConvertRelativePathToFull(Plugin->GetBaseDir());
			// Staged copy beside the plugin's own module binary (editor/modular builds,
			// BuildPlugin output, precompiled release zips).
			CandidatePaths.Add(FPaths::Combine(BaseDir, TEXT("Binaries"), TEXT("Win64"), TEXT("Spout.dll")));
			// The SDK copy under Source/ThirdParty (source/editor builds before first stage, and raw BuildPlugin
			// output such as Fab's, which carries no Binaries/Win64/Spout.dll).
			CandidatePaths.Add(FPaths::Combine(BaseDir, TEXT("Source"), TEXT("ThirdParty"), TEXT("Spout"), TEXT("lib"), TEXT("amd64"), TEXT("Spout.dll")));
		}
		else
		{
			UE_LOG(LogSpoutPlugin, Warning,
				TEXT("Could not locate the SpoutPlugin descriptor via IPluginManager; falling back to project/executable search paths for Spout.dll."));
		}

		// Packaged (monolithic) games: the plugin module is linked into the game executable,
		// so the RuntimeDependencies target $(BinaryOutputDir) resolves to the PROJECT's
		// Binaries/Win64 next to the executable — the plugin's own Binaries folder is not
		// staged at all in that layout.
		CandidatePaths.Add(FPaths::ConvertRelativePathToFull(
			FPaths::Combine(FPaths::ProjectDir(), TEXT("Binaries"), TEXT("Win64"), TEXT("Spout.dll"))));
		// Executable directory, for staged layouts where the running binary does not live
		// under ProjectDir (e.g. content-only projects packaged against a shared game exe).
		CandidatePaths.Add(FPaths::Combine(FString(FPlatformProcess::BaseDir()), TEXT("Spout.dll")));

		IFileManager& FileManager = IFileManager::Get();

		FString DllToLoad;
		for (const FString& Candidate : CandidatePaths)
		{
			if (FileManager.FileExists(*Candidate))
			{
				DllToLoad = Candidate;
				break;
			}
		}

		if (DllToLoad.IsEmpty())
		{
			// Last resort: let the OS resolve the bare name through the standard search
			// order (which includes the executable directory and PATH). Covers layouts
			// none of the explicit candidates anticipate.
			if (void* SearchOrderHandle = FPlatformProcess::GetDllHandle(TEXT("Spout.dll")))
			{
				UE_LOG(LogSpoutPlugin, Log, TEXT("Loaded Spout.dll via the OS search order (no explicit candidate path existed)."));
				return SearchOrderHandle;
			}

			UE_LOG(LogSpoutPlugin, Error,
				TEXT("Spout.dll not found. Spout is disabled. Paths checked: %s. ")
				TEXT("Precompiled releases must ship Spout.dll in the plugin's Binaries/Win64; packaged games stage it next to the game executable automatically."),
				*FString::Join(CandidatePaths, TEXT(", ")));
			return nullptr;
		}

		// Push the containing directory onto the loader search path while loading so any
		// co-located dependency of Spout.dll also resolves, then restore it immediately.
		const FString DllDir = FPaths::GetPath(DllToLoad);
		FPlatformProcess::PushDllDirectory(*DllDir);
		void* Handle = FPlatformProcess::GetDllHandle(*DllToLoad);
		FPlatformProcess::PopDllDirectory(*DllDir);

		if (Handle == nullptr)
		{
			UE_LOG(LogSpoutPlugin, Error,
				TEXT("Failed to load Spout.dll from '%s'. Spout is disabled."), *DllToLoad);
		}
		else
		{
			UE_LOG(LogSpoutPlugin, Log, TEXT("Loaded Spout.dll from '%s'."), *DllToLoad);
		}

		return Handle;
	}
}
#endif // PLATFORM_WINDOWS

void FSpoutModule::StartupModule()
{
	// D3D and Spout resources are created on first use; only spare frame-count objects are built ahead (below).
	UE_LOG(LogSpoutPlugin, Log, TEXT("Spout Plugin Loaded"));

#if PLATFORM_WINDOWS
	// Explicitly load Spout.dll so its delay-loaded imports bind on first Spout call
	// instead of crashing with 0xC06D007E.
	SpoutDllHandle = LoadSpoutRuntime();
	// Spare frame-count objects, built by a background task now rather than on the game or render thread when the
	// first streams open. A commandlet starts them only if it initializes the interop context.
	if (!IsRunningCommandlet())
	{
		StartSpoutSdkFrameSyncBackendPrewarm();
	}
	// The asynchronous sender's flush and world-tick hooks (the default render-target send). They do nothing
	// while no asynchronous sender exists.
	FSpoutAsyncSendStream::RegisterHooks();
#endif
	// The end of a Play In Editor session closes that session's streams: see USpoutSubsystem.
}

void FSpoutModule::ShutdownModule()
{
	// Ensure all DX/Spout resources are properly released before module teardown.
	USpoutBPFunctionLibrary::GlobalShutdown();

#if PLATFORM_WINDOWS
	// After the shutdown: its flush step needs the flush hook to resolve what asynchronous senders still owe.
	FSpoutAsyncSendStream::UnregisterHooks();
	// The context shutdown above already drained the frame-sync pool. Draining again costs nothing and keeps the spare
	// backends and their background fill, whose SDK code lives in Spout.dll, from outliving the DLL if that shutdown
	// returned early.
	DrainSpoutSdkFrameSyncBackendPool();
	if (SpoutDllHandle != nullptr)
	{
		FPlatformProcess::FreeDllHandle(SpoutDllHandle);
		SpoutDllHandle = nullptr;
	}
#endif

	UE_LOG(LogSpoutPlugin, Log, TEXT("Spout Plugin Unloaded"));
}

#undef LOCTEXT_NAMESPACE
IMPLEMENT_MODULE(FSpoutModule, SpoutPlugin)
