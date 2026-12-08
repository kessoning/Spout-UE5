// Copyright (c) 2026 Giovanni Muzio (Kesson)
// SPDX-License-Identifier: MIT
// Spout plugin for Unreal Engine 5 - https://github.com/kessoning/Spout-UE5

#include "SpoutSenderExtras.h"
#include "SpoutLockRank.h"
#include "SpoutModule.h"
#include "Containers/StringConv.h"
#include "Misc/ScopeRWLock.h"
#include <atomic>

namespace
{
	/**
	 * How long a publish waits for the buffer's mutex. A receiver holds it only for a copy of a few kilobytes, so a
	 * wait longer than this means a stalled peer, and the frame is not held back for it.
	 */
	constexpr uint32 WriteLockTimeoutMs = 1;
	/** Creating the buffer writes its header under the same mutex; it happens once per sender. */
	constexpr uint32 OpenLockTimeoutMs = 10;

	struct FNameExtras
	{
		FSpoutFramePayloadPtr FrameData;
		bool bSignalFrameSync = false;
	};

	struct FExtrasTable
	{
		FSpoutRWLock Lock{ESpoutLockRank::SenderExtras};
		TMap<FName, FNameExtras> ByName;
		/** ByName.Num(), readable without the lock: the publish path's "nothing to do" check. */
		std::atomic<int32> Count{ 0 };
	};

	FExtrasTable& Table()
	{
		static FExtrasTable Instance;
		return Instance;
	}

	/** Game thread, under the write lock: drops an entry that no longer asks for anything. */
	void RemoveIfEmptyLocked(FExtrasTable& T, FName SenderName)
	{
		const FNameExtras* Found = T.ByName.Find(SenderName);
		if (Found && !Found->FrameData.IsValid() && !Found->bSignalFrameSync)
		{
			T.ByName.Remove(SenderName);
		}
		T.Count.store(T.ByName.Num(), std::memory_order_release);
	}
}

namespace SpoutSenderExtras
{
	int32 ResolveCapacity(int32 RequestedBytes)
	{
		using namespace SpoutFrameData;
		const int32 Clamped = FMath::Clamp(RequestedBytes, MinCapacityBytes, MaxCapacityBytes);
		constexpr int32 Page = 4096;
		return FMath::Min(((Clamped + Page - 1) / Page) * Page, MaxCapacityBytes);
	}

	ESetFrameDataResult SetFrameData(FName SenderName, const FString& Text, int32 CapacityBytes)
	{
		check(IsInGameThread());
		if (SenderName.IsNone())
		{
			return ESetFrameDataResult::InvalidName;
		}
		TSharedRef<FSpoutFramePayload, ESPMode::ThreadSafe> Payload = MakeShared<FSpoutFramePayload, ESPMode::ThreadSafe>();
		Payload->CapacityBytes = ResolveCapacity(CapacityBytes);
		const FTCHARToUTF8 Utf8(*Text);
		if (Utf8.Length() > Payload->CapacityBytes)
		{
			return ESetFrameDataResult::TooLarge;
		}
		Payload->Bytes.Append(Utf8.Get(), Utf8.Length());

		FExtrasTable& T = Table();
		FSpoutRWScopeLock Lock(T.Lock, SLT_Write);
		T.ByName.FindOrAdd(SenderName).FrameData = Payload;
		T.Count.store(T.ByName.Num(), std::memory_order_release);
		return ESetFrameDataResult::Set;
	}

	void SetFrameSync(FName SenderName, bool bEnabled)
	{
		check(IsInGameThread());
		if (SenderName.IsNone())
		{
			return;
		}
		FExtrasTable& T = Table();
		// The common case, a sender sending every frame with the option unchanged, takes the read lock only.
		{
			FSpoutRWScopeLock Lock(T.Lock, SLT_ReadOnly);
			const FNameExtras* Found = T.ByName.Find(SenderName);
			if ((Found ? Found->bSignalFrameSync : false) == bEnabled)
			{
				return;
			}
		}
		FSpoutRWScopeLock Lock(T.Lock, SLT_Write);
		T.ByName.FindOrAdd(SenderName).bSignalFrameSync = bEnabled;
		RemoveIfEmptyLocked(T, SenderName);
	}

	void Restore(FName SenderName, const FSpoutSendExtras& Extras)
	{
		check(IsInGameThread());
		if (SenderName.IsNone() || Extras.IsEmpty())
		{
			return;
		}
		FExtrasTable& T = Table();
		FSpoutRWScopeLock Lock(T.Lock, SLT_Write);
		FNameExtras& Entry = T.ByName.FindOrAdd(SenderName);
		Entry.FrameData = Extras.FrameData;
		Entry.bSignalFrameSync = Extras.bSignalFrameSync;
		T.Count.store(T.ByName.Num(), std::memory_order_release);
	}

	void Forget(FName SenderName)
	{
		check(IsInGameThread());
		FExtrasTable& T = Table();
		if (T.Count.load(std::memory_order_acquire) == 0)
		{
			return;
		}
		FSpoutRWScopeLock Lock(T.Lock, SLT_Write);
		T.ByName.Remove(SenderName);
		T.Count.store(T.ByName.Num(), std::memory_order_release);
	}

	void Reset()
	{
		FExtrasTable& T = Table();
		FSpoutRWScopeLock Lock(T.Lock, SLT_Write);
		T.ByName.Reset();
		T.Count.store(0, std::memory_order_release);
	}

	bool IsUnused()
	{
		return Table().Count.load(std::memory_order_acquire) == 0;
	}

	FSpoutSendExtras Capture(FName SenderName)
	{
		FSpoutSendExtras Extras;
		Extras.bCaptured = true;
		FExtrasTable& T = Table();
		if (T.Count.load(std::memory_order_acquire) == 0)
		{
			return Extras;
		}
		FSpoutRWScopeLock Lock(T.Lock, SLT_ReadOnly);
		if (const FNameExtras* Found = T.ByName.Find(SenderName))
		{
			Extras.FrameData = Found->FrameData;
			Extras.bSignalFrameSync = Found->bSignalFrameSync;
		}
		return Extras;
	}
}

FSpoutSendExtras FSpoutSenderPublishExtras::Resolve(FName SenderName, const FSpoutSendExtras& Extras) const
{
	return Extras.bCaptured ? Extras : SpoutSenderExtras::Capture(SenderName);
}

void FSpoutSenderPublishExtras::BeforePublish(FName SenderName, const ANSICHAR* Utf8SenderName, const FSpoutSendExtras& Extras)
{
	if (!Extras.bCaptured && SpoutSenderExtras::IsUnused())
	{
		return;
	}
	const FSpoutSendExtras Resolved = Resolve(SenderName, Extras);
	if (!Resolved.FrameData.IsValid())
	{
		return;
	}

	FSpoutScopeLock Lock(&Mutex);
	if (Resolved.FrameData == LastWritten || bWriterFailed)
	{
		return;
	}
	if (!Writer.IsOpen())
	{
		if (!Writer.Open(Utf8SenderName, Resolved.FrameData->CapacityBytes, OpenLockTimeoutMs))
		{
			bWriterFailed = true;
			UE_LOG(LogSpoutPlugin, Warning,
				TEXT("Spout sender '%s': its frame data buffer could not be created, so no frame data is published until the sender is opened again."),
				*SenderName.ToString());
			return;
		}
	}
	using SpoutFrameData::EWriteResult;
	const EWriteResult Result = Writer.Write(Resolved.FrameData->Bytes.GetData(), Resolved.FrameData->Bytes.Num(), WriteLockTimeoutMs);
	if (Result == EWriteResult::Written)
	{
		LastWritten = Resolved.FrameData;
	}
	else if (Result == EWriteResult::TooLarge)
	{
		// The buffer already existed with a smaller size (created earlier with another size, or by a receiver still
		// holding it). The text is skipped rather than cut, so a reader never parses a truncated document.
		LastWritten = Resolved.FrameData;
		if (!bTooLargeLogged)
		{
			bTooLargeLogged = true;
			UE_LOG(LogSpoutPlugin, Warning,
				TEXT("Spout sender '%s': frame data of %d bytes does not fit its buffer of %d bytes, so it was not published. ")
				TEXT("The buffer keeps the size it was created with until the sender closes."),
				*SenderName.ToString(), Resolved.FrameData->Bytes.Num(), Writer.GetCapacity());
		}
	}
	// Busy: a reader held the buffer; LastWritten is unchanged, so the same data is written with a later frame.
}

void FSpoutSenderPublishExtras::AfterPublish(FName SenderName, const ANSICHAR* Utf8SenderName, const FSpoutSendExtras& Extras)
{
	if (!Extras.bCaptured && SpoutSenderExtras::IsUnused())
	{
		return;
	}
	const FSpoutSendExtras Resolved = Resolve(SenderName, Extras);
	if (!Resolved.bSignalFrameSync)
	{
		return;
	}
	FSpoutScopeLock Lock(&Mutex);
	if (!Signal.IsOpen() && !bSignalFailed)
	{
		bSignalFailed = !Signal.Open(Utf8SenderName);
		if (bSignalFailed)
		{
			UE_LOG(LogSpoutPlugin, Warning,
				TEXT("Spout sender '%s': its frame sync event could not be created, so frame sync is not signalled until the sender is opened again."),
				*SenderName.ToString());
		}
	}
	if (Signal.IsOpen())
	{
		Signal.Signal();
	}
}

void FSpoutSenderPublishExtras::Close()
{
	FSpoutScopeLock Lock(&Mutex);
	Writer.Close();
	Signal.Close();
	LastWritten.Reset();
	bWriterFailed = false;
	bTooLargeLogged = false;
	bSignalFailed = false;
}
