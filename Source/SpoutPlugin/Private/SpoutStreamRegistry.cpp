// Copyright (c) 2025-2026 Giovanni Muzio (Kesson)
// SPDX-License-Identifier: MIT
// Spout plugin for Unreal Engine 5 - https://github.com/kessoning/Spout-UE5

/**
 * Implements the stream registry and the release of each role's shared resources and Spout name.
 */
#include "SpoutStreamRegistry.h"
#include "ProfilingDebugging/CpuProfilerTrace.h"
#include "SpoutAsyncSend.h"
#include "SpoutD3DContext.h"
#include "SpoutModule.h"
#include "SpoutValidation.h"

bool FSpoutSdkSenderNameBackend::CreateSender(const ANSICHAR* Utf8Name, uint32 Width, uint32 Height, void* SharedHandle, uint32 Format)
{
	FSpoutD3DContext& Context = FSpoutD3DContext::Get();
	FSpoutSafeSenderNames* SenderNames = Context.GetSenderNames();
	if (!SenderNames)
	{
		return false;
	}

	// The adapter owns exact-name registration under the SDK's cross-process registry lock.
	FSpoutScopeLock SpoutLock(&Context.GetSpoutMutex());
	return SenderNames->CreateSenderExact(
		Utf8Name,
		Width,
		Height,
		static_cast<HANDLE>(SharedHandle),
		static_cast<DWORD>(Format));
}

bool FSpoutSdkSenderNameBackend::UpdateSender(const ANSICHAR* Utf8Name, uint32 Width, uint32 Height, void* SharedHandle, uint32 Format)
{
	FSpoutD3DContext& Context = FSpoutD3DContext::Get();
	spoutSenderNames* SenderNames = Context.GetSenderNames();
	if (!SenderNames)
	{
		return false;
	}

	FSpoutScopeLock SpoutLock(&Context.GetSpoutMutex());
	return SenderNames->UpdateSender(
		Utf8Name,
		Width,
		Height,
		static_cast<HANDLE>(SharedHandle),
		static_cast<DWORD>(Format));
}

void FSpoutSdkSenderNameBackend::ReleaseSenderName(const ANSICHAR* Utf8Name)
{
	FSpoutD3DContext& Context = FSpoutD3DContext::Get();
	spoutSenderNames* SenderNames = Context.GetSenderNames();
	if (!SenderNames)
	{
		return;
	}

	FSpoutScopeLock SpoutLock(&Context.GetSpoutMutex());
	SenderNames->ReleaseSenderName(Utf8Name);
}

FSpoutStreamEntry::FSpoutStreamEntry(FName InName, ESpoutType InType)
	: Name(InName)
	, Type(InType)
	, FrameSync(MakeSpoutSdkFrameSyncBackend())
{
	// Encode once. A name that fails validation leaves Utf8Name empty, so HasValidName() is false
	// and no SDK call is ever made with it.
	const SpoutValidation::EResult NameResult = SpoutValidation::ValidateName(InName, &Utf8Name);
	if (NameResult != SpoutValidation::EResult::Ok)
	{
		UE_LOG(LogSpoutPlugin, Warning,
			TEXT("Spout stream '%s' has an unusable name (%s); it cannot be registered or queried."),
			*InName.ToString(),
			SpoutValidation::ToString(NameResult));
	}
}

FSpoutSenderEntry::FSpoutSenderEntry(FName InName)
	: FSpoutStreamEntry(InName, ESpoutType::Sender)
{
}

FSpoutSenderEntry::~FSpoutSenderEntry()
{
#if PLATFORM_WINDOWS
	// The asynchronous sender first, and outside ResourceMutex: its worker takes that lock to install, and the stop
	// waits for the worker to resolve the frames it owes (one access attempt each) and to exit. No render command
	// holds this entry any more, so nothing can hand the stream another frame.
	TSharedPtr<FSpoutAsyncSendStream, ESPMode::ThreadSafe> Stream;
	{
		FSpoutScopeLock Lock(&ResourceMutex);
		Stream = MoveTemp(AsyncSend);
	}
	if (Stream)
	{
		Stream->Stop();
	}
#endif
	// Ensure shared handles are released before destruction.
	ReleaseResources();
}

void FSpoutSenderEntry::ReleaseResources()
{
	// Release shared textures and native resources under lock.
	FSpoutScopeLock Lock(&ResourceMutex);
	TRACE_CPUPROFILER_EVENT_SCOPE(Spout_ReleaseNativeResources);

	// Only the destructor calls this, after it stopped the asynchronous sender (which must not be stopped under this lock).
	check(!AsyncSend.IsValid());

	// The shared-slot send: its destructor hands it to the retirement list with its outstanding GPU work, which
	// releases it once that work is proven finished. Nothing here waits for the GPU.
	RenderState.SlotSend.Reset();
	RenderState.SlotSendRefusedFor = FSpoutSlotSend::FIdentity();

	// Close the cross-process protocol next, while the texture it names still exists. By this
	// point the ordered teardown has already flushed rendering commands, so no access scope can be
	// live; FSpoutFrameSync::Close says so out loud if one somehow is.
	FrameSync.Close();
	PublishExtras.Close();

	if (bSharedTextureWriteUnproven)
	{
		// A native copy into it was never proven finished: only the native device's removal may release it.
		SpoutRetireUnprovenTexture(MoveTemp(SharedTexture), FString::Printf(TEXT("the shared texture of sender '%s'"), *Name.ToString()));
		bSharedTextureWriteUnproven = false;
	}
	SharedTexture.Reset();

	SharedHandle = nullptr;
	SharedFormat = DXGI_FORMAT_UNKNOWN;

	// Release the Spout name only when the registration state says this plugin owns it, and
	// only through the name the registration itself recorded at CreateSender time. Releasing
	// unconditionally would remove a name that either never registered or, worse, belongs to
	// a different process that has taken it.
	FSpoutSdkSenderNameBackend Backend;
	Registration.Release(Backend);
}

FSpoutReceiverEntry::FSpoutReceiverEntry(FName InName)
	: FSpoutStreamEntry(InName, ESpoutType::Receiver)
{
}

FSpoutReceiverEntry::~FSpoutReceiverEntry()
{
	// Ensure shared handles are released before destruction.
	ReleaseResources();
}

void FSpoutReceiverEntry::ReleaseResources()
{
	// Release shared textures and native resources under lock.
	FSpoutScopeLock Lock(&ResourceMutex);
	TRACE_CPUPROFILER_EVENT_SCOPE(Spout_ReleaseNativeResources);

	// The asynchronous receive first: its worker thread is the one that takes Spout access for this
	// stream. Destroying it stops the worker, which finishes a transfer in progress and gives access
	// back before it exits. The worker takes none of the locks held here.
	RenderState.Async.Reset();
	RenderState.AsyncRefusedFor = FSpoutAsyncStream::FIdentity();
	bAsyncReceiveActive.store(false);

	// The shared-slot receive: its destructor hands it to the retirement list with its outstanding GPU work, which
	// releases it once that work is proven finished. Nothing here waits for the GPU.
	RenderState.SlotReceive.Reset();
	RenderState.SlotReceiveRefusedFor = FSpoutSlotReceive::FIdentity();

	// Close the cross-process protocol next, while the texture it names still exists. By this
	// point the ordered teardown has already flushed rendering commands, so no access scope can be
	// live; FSpoutFrameSync::Close says so out loud if one somehow is.
	FrameSync.Close();

	SharedTexture.Reset();
	StagingTexture.Reset();
	StagingReservation.Reset();
	CpuCompletion.Reset();
	RenderState.ReceivedFrame.SafeRelease();
	RenderState.ReceivedFrameNumber = 0;
	RenderState.DestinationDeliveries.Empty();

	SharedHandle = nullptr;
	SharedFormat = DXGI_FORMAT_UNKNOWN;
}

FSpoutStreamRegistry& FSpoutStreamRegistry::Get()
{
	static FSpoutStreamRegistry Instance;
	return Instance;
}

namespace
{
	template <typename EntryType>
	TSharedPtr<EntryType> FindOrAddEntry(TMap<FName, TSharedPtr<EntryType>>& Map, const FName& Name)
	{
		if (const TSharedPtr<EntryType>* Existing = Map.Find(Name))
		{
			return *Existing;
		}
		TSharedPtr<EntryType> NewEntry;
		{
			TRACE_CPUPROFILER_EVENT_SCOPE(Spout_ConstructRegistryEntry);
			NewEntry = MakeShared<EntryType>(Name);
		}
		Map.Add(Name, NewEntry);
		return NewEntry;
	}

	template <typename EntryType>
	TSharedPtr<EntryType> FindEntry(const TMap<FName, TSharedPtr<EntryType>>& Map, const FName& Name)
	{
		const TSharedPtr<EntryType>* Existing = Map.Find(Name);
		return Existing ? *Existing : nullptr;
	}
}

TSharedPtr<FSpoutSenderEntry> FSpoutStreamRegistry::FindOrAddSender(const FName& Name)
{
	FSpoutScopeLock Lock(&Mutex);
	return FindOrAddEntry(Senders, Name);
}

TSharedPtr<FSpoutSenderEntry> FSpoutStreamRegistry::FindSender(const FName& Name)
{
	FSpoutScopeLock Lock(&Mutex);
	return FindEntry(Senders, Name);
}

TSharedPtr<FSpoutReceiverEntry> FSpoutStreamRegistry::FindOrAddReceiver(const FName& Name)
{
	FSpoutScopeLock Lock(&Mutex);
	return FindOrAddEntry(Receivers, Name);
}

TSharedPtr<FSpoutReceiverEntry> FSpoutStreamRegistry::FindReceiver(const FName& Name)
{
	FSpoutScopeLock Lock(&Mutex);
	return FindEntry(Receivers, Name);
}

TSharedPtr<FSpoutStreamEntry> FSpoutStreamRegistry::Find(const FName& Name, ESpoutType Type)
{
	if (Type == ESpoutType::Sender)
	{
		return FindSender(Name);
	}
	return FindReceiver(Name);
}

void FSpoutStreamRegistry::Remove(const FName& Name, ESpoutType Type)
{
	// Move the entry out under the lock and let it destruct after the lock is dropped. Destroying it in place would
	// run the entry's destructor, which takes its ResourceMutex and then the process-local Spout mutex, while still
	// holding the registry mutex. Keeping registry removal to a plain map operation avoids that widened lock scope.
	TSharedPtr<FSpoutStreamEntry> Removed;
	{
		FSpoutScopeLock Lock(&Mutex);
		if (Type == ESpoutType::Sender)
		{
			TSharedPtr<FSpoutSenderEntry> Sender;
			Senders.RemoveAndCopyValue(Name, Sender);
			Removed = MoveTemp(Sender);
		}
		else
		{
			TSharedPtr<FSpoutReceiverEntry> Receiver;
			Receivers.RemoveAndCopyValue(Name, Receiver);
			Removed = MoveTemp(Receiver);
		}
	}
}

void FSpoutStreamRegistry::Clear()
{
	// Same reasoning as Remove, for every entry at once.
	TArray<TSharedPtr<FSpoutSenderEntry>> RemovedSenders;
	TArray<TSharedPtr<FSpoutReceiverEntry>> RemovedReceivers;
	{
		FSpoutScopeLock Lock(&Mutex);
		Senders.GenerateValueArray(RemovedSenders);
		Senders.Empty();
		Receivers.GenerateValueArray(RemovedReceivers);
		Receivers.Empty();
	}
}

int32 FSpoutStreamRegistry::Num() const
{
	FSpoutScopeLock Lock(&Mutex);
	return Senders.Num() + Receivers.Num();
}
