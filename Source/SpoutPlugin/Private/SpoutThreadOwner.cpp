// Copyright (c) 2026 Giovanni Muzio (Kesson)
// SPDX-License-Identifier: MIT
#include "SpoutThreadOwner.h"
#include "HAL/PlatformTLS.h"
#include "RenderingThread.h"
#include "SpoutModule.h"

namespace
{
	thread_local int32* GThreadOwnerCaptureCount = nullptr;
	// Scopes on this thread that flushed rendering and may use the rendering thread's state (tests only).
	thread_local int32 GFlushedRenderingDepth = 0;

	FSpoutMutex GReportedMutex{ESpoutLockRank::ThreadOwnerReport};
	TSet<FString> GReported;
}

bool SpoutThreadOwner::IsCurrent(ESpoutThreadOwner Owner)
{
	if (!GIsGameThreadIdInitialized)
	{
		return true;
	}
	const bool bOnGameThread = FPlatformTLS::GetCurrentThreadId() == GGameThreadId;
	switch (Owner)
	{
	case ESpoutThreadOwner::GameThread:
		return bOnGameThread;
	case ESpoutThreadOwner::RenderingThread:
		return !bOnGameThread || !GIsThreadedRendering || GFlushedRenderingDepth > 0;
	}
	return false;
}

const TCHAR* SpoutThreadOwner::GetName(ESpoutThreadOwner Owner)
{
	switch (Owner)
	{
	case ESpoutThreadOwner::GameThread: return TEXT("game thread");
	case ESpoutThreadOwner::RenderingThread: return TEXT("rendering thread");
	}
	return TEXT("unknown thread");
}

void SpoutThreadOwner::ReportViolation(const TCHAR* State, ESpoutThreadOwner Owner)
{
	if (GThreadOwnerCaptureCount)
	{
		++*GThreadOwnerCaptureCount;
		return;
	}
	{
		FSpoutScopeLock Lock(&GReportedMutex);
		bool bAlreadyReported = false;
		GReported.Add(State, &bAlreadyReported);
		if (bAlreadyReported)
		{
			return;
		}
	}
	// The marker text is what the automation runner looks for in the log.
	UE_LOG(LogSpoutPlugin, Error, TEXT("Spout thread ownership violation: %s used off the %s"), State, GetName(Owner));
	FDebug::DumpStackTraceToLog(TEXT("Call stack of the thread ownership report above:"), ELogVerbosity::Log);
}

SpoutThreadOwner::FScopedFlushedRenderingThread::FScopedFlushedRenderingThread()
{
	check(IsInGameThread());
	FlushRenderingCommands();
	++GFlushedRenderingDepth;
}

SpoutThreadOwner::FScopedFlushedRenderingThread::~FScopedFlushedRenderingThread()
{
	--GFlushedRenderingDepth;
}

SpoutThreadOwner::FScopedCapture::FScopedCapture()
	: Previous(GThreadOwnerCaptureCount)
{
	GThreadOwnerCaptureCount = &Count;
}

SpoutThreadOwner::FScopedCapture::~FScopedCapture()
{
	GThreadOwnerCaptureCount = Previous;
}
