// Copyright (c) 2026 Giovanni Muzio (Kesson)
// SPDX-License-Identifier: MIT
// Spout plugin for Unreal Engine 5 - https://github.com/kessoning/Spout-UE5

#include "SpoutSyncEvent.h"

#if PLATFORM_WINDOWS
#include "Windows/AllowWindowsPlatformTypes.h"
#include "Windows/WindowsHWrapper.h"
#include "Windows/HideWindowsPlatformTypes.h"
#include <cstring>

namespace
{
	// spoutFrameCount formats the name into a 256-byte buffer with sprintf_s, so a longer name
	// could never match an SDK application's event.
	constexpr int32 SdkEventNameBytes = 256;
	constexpr char EventSuffix[] = "_Sync_Event";
}

bool SpoutSyncEvent::MakeName(const ANSICHAR* Utf8SenderName, TArray<ANSICHAR>& OutName)
{
	OutName.Reset();
	if (!Utf8SenderName || !Utf8SenderName[0])
	{
		return false;
	}
	const int32 NameBytes = static_cast<int32>(std::strlen(Utf8SenderName));
	const int32 Total = NameBytes + static_cast<int32>(sizeof(EventSuffix)); // includes the terminator
	if (Total > SdkEventNameBytes)
	{
		return false;
	}
	OutName.SetNumUninitialized(Total);
	std::memcpy(OutName.GetData(), Utf8SenderName, NameBytes);
	std::memcpy(OutName.GetData() + NameBytes, EventSuffix, sizeof(EventSuffix));
	return true;
}

FSpoutSyncEventSignal::~FSpoutSyncEventSignal()
{
	Close();
}

bool FSpoutSyncEventSignal::Open(const ANSICHAR* Utf8SenderName)
{
	Close();
	TArray<ANSICHAR> Name;
	if (!SpoutSyncEvent::MakeName(Utf8SenderName, Name))
	{
		return false;
	}
	// Same parameters as the SDK's OpenFrameSync: auto-reset, initially clear. If the event
	// already exists the call returns it and the parameters are ignored.
	Handle = ::CreateEventA(nullptr, /*bManualReset*/ 0, /*bInitialState*/ 0, Name.GetData());
	return Handle != nullptr;
}

void FSpoutSyncEventSignal::Close()
{
	if (Handle)
	{
		::CloseHandle(static_cast<HANDLE>(Handle));
		Handle = nullptr;
	}
}

void FSpoutSyncEventSignal::Signal() const
{
	if (Handle)
	{
		::SetEvent(static_cast<HANDLE>(Handle));
	}
}

FSpoutSyncEventWaiter::~FSpoutSyncEventWaiter()
{
	Close();
}

bool FSpoutSyncEventWaiter::TryOpen(const ANSICHAR* Utf8SenderName)
{
	Close();
	TArray<ANSICHAR> Name;
	if (!SpoutSyncEvent::MakeName(Utf8SenderName, Name))
	{
		return false;
	}
	Handle = ::OpenEventA(SYNCHRONIZE, /*bInheritHandle*/ 0, Name.GetData());
	return Handle != nullptr;
}

void FSpoutSyncEventWaiter::Close()
{
	if (Handle)
	{
		::CloseHandle(static_cast<HANDLE>(Handle));
		Handle = nullptr;
	}
}

bool FSpoutSyncEventWaiter::Wait(uint32 TimeoutMilliseconds) const
{
	return Handle && ::WaitForSingleObject(static_cast<HANDLE>(Handle), TimeoutMilliseconds) == WAIT_OBJECT_0;
}

#endif // PLATFORM_WINDOWS
