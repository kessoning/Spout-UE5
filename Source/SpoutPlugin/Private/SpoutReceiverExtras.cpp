// Copyright (c) 2026 Giovanni Muzio (Kesson)
// SPDX-License-Identifier: MIT
// Spout plugin for Unreal Engine 5 - https://github.com/kessoning/Spout-UE5

#include "SpoutReceiverExtras.h"
#include "SpoutLockRank.h"
#include "SpoutD3DContext.h"
#include "SpoutFrameData.h"
#include "Containers/StringConv.h"
#include "HAL/PlatformTime.h"
#include "Misc/ScopeRWLock.h"
#include <atomic>

namespace
{
	/** How long a read waits for the buffer's mutex; the sender holds it only while it writes a few kilobytes. */
	constexpr uint32 ReadLockTimeoutMs = 1;
	/**
	 * A sender that publishes no data is looked for again at most this often, not on every call; an open buffer's
	 * sender is checked as often for still running, since the buffer outlives its sender while a reader holds it.
	 */
	constexpr double RecheckIntervalSeconds = 0.5;

	struct FDataReader
	{
		FSpoutFrameDataReader Reader;
		TArray<ANSICHAR> Bytes;
		FString LastText;
		double NextCheck = 0.0;
	};

	/** Whether Spout lists the sender as running. */
	bool IsSenderRunning(const ANSICHAR* Utf8Name)
	{
		FSpoutD3DContext& Context = FSpoutD3DContext::Get();
		spoutSenderNames* SenderNames = Context.IsSpoutAvailable() ? Context.GetSenderNames() : nullptr;
		if (!SenderNames)
		{
			return false;
		}
		unsigned int Width = 0, Height = 0;
		DWORD Format = 0;
		HANDLE Handle = nullptr;
		FSpoutScopeLock SpoutLock(&Context.GetSpoutMutex());
		return SenderNames->GetSenderInfo(Utf8Name, Width, Height, Handle, Format);
	}

	/** Game thread only: the readers of the names whose data has been asked for. */
	TMap<FName, TUniquePtr<FDataReader>>& Readers()
	{
		static TMap<FName, TUniquePtr<FDataReader>> Instance;
		return Instance;
	}

	struct FSyncSettings
	{
		FSpoutRWLock Lock{ESpoutLockRank::ReceiverExtras};
		TSet<FName> Waiting;
		std::atomic<uint32> Version{ 0 };
	};

	FSyncSettings& SyncSettings()
	{
		static FSyncSettings Instance;
		return Instance;
	}
}

namespace SpoutReceiverExtras
{
	bool GetFrameData(FName SenderName, FString& OutText)
	{
		check(IsInGameThread());
		OutText.Reset();
		if (SenderName.IsNone())
		{
			return false;
		}
		TUniquePtr<FDataReader>& Slot = Readers().FindOrAdd(SenderName);
		if (!Slot)
		{
			Slot = MakeUnique<FDataReader>();
		}
		FDataReader& Data = *Slot;
		const double Now = FPlatformTime::Seconds();
		if (Now >= Data.NextCheck)
		{
			Data.NextCheck = Now + RecheckIntervalSeconds;
			const FTCHARToUTF8 Utf8Name(*SenderName.ToString());
			if (!IsSenderRunning(Utf8Name.Get()))
			{
				Data.Reader.Close();
				Data.LastText.Reset();
				return false;
			}
			if (!Data.Reader.IsOpen())
			{
				Data.Reader.TryOpen(Utf8Name.Get());
			}
		}
		if (!Data.Reader.IsOpen())
		{
			return false;
		}
		if (Data.Reader.Read(Data.Bytes, ReadLockTimeoutMs))
		{
			const FUTF8ToTCHAR Text(Data.Bytes.GetData(), Data.Bytes.Num());
			Data.LastText = FString(Text.Length(), Text.Get());
		}
		// A read that could not take the buffer (the sender was writing) keeps the last text read.
		OutText = Data.LastText;
		return true;
	}

	void SetWaitForSenderSync(FName SenderName, bool bWait)
	{
		check(IsInGameThread());
		if (SenderName.IsNone())
		{
			return;
		}
		FSyncSettings& S = SyncSettings();
		FSpoutRWScopeLock Lock(S.Lock, SLT_Write);
		const bool bChanged = bWait ? !S.Waiting.Contains(SenderName) : S.Waiting.Contains(SenderName);
		if (!bChanged)
		{
			return;
		}
		if (bWait)
		{
			S.Waiting.Add(SenderName);
		}
		else
		{
			S.Waiting.Remove(SenderName);
		}
		S.Version.fetch_add(1, std::memory_order_release);
	}

	uint32 GetSyncSettingsVersion()
	{
		return SyncSettings().Version.load(std::memory_order_acquire);
	}

	bool WantsSenderSync(FName SenderName)
	{
		FSyncSettings& S = SyncSettings();
		FSpoutRWScopeLock Lock(S.Lock, SLT_ReadOnly);
		return S.Waiting.Contains(SenderName);
	}

	void Forget(FName SenderName)
	{
		check(IsInGameThread());
		Readers().Remove(SenderName);
		SetWaitForSenderSync(SenderName, false);
	}

	void Reset()
	{
		Readers().Reset();
		FSyncSettings& S = SyncSettings();
		FSpoutRWScopeLock Lock(S.Lock, SLT_Write);
		if (S.Waiting.Num() > 0)
		{
			S.Waiting.Reset();
			S.Version.fetch_add(1, std::memory_order_release);
		}
	}
}
