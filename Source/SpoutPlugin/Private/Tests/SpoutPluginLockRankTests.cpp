// Copyright (c) 2026 Giovanni Muzio (Kesson)
// SPDX-License-Identifier: MIT
// Spout plugin for Unreal Engine 5 - https://github.com/kessoning/Spout-UE5

// The run-time lock order check (SpoutLockRank.h). Every test counts violations through
// SpoutLockRank::FScopedCapture, so a deliberate inversion here is counted rather than reported,
// and the lock order check in the automation runner stays quiet.
#include "Misc/AutomationTest.h"
#if SPOUT_WITH_TESTS
#include "SpoutLockRank.h"

#if SPOUT_CHECK_LOCK_RANKS

#define SPOUT_LOCKRANK_FLAGS (EAutomationTestFlags::EditorContext | EAutomationTestFlags::CommandletContext | EAutomationTestFlags::EngineFilter)

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSpoutLockRankInOrder, "SpoutPlugin.LockOrder.LocksTakenInRankOrderPass", SPOUT_LOCKRANK_FLAGS)
bool FSpoutLockRankInOrder::RunTest(const FString&)
{
	FSpoutMutex Session(ESpoutLockRank::Session);
	FSpoutMutex Registry(ESpoutLockRank::Registry);
	FSpoutMutex Resource(ESpoutLockRank::Resource);
	FSpoutMutex Context(ESpoutLockRank::NativeContext);

	SpoutLockRank::FScopedCapture Capture;
	{
		FSpoutScopeLock A(&Session);
		FSpoutScopeLock B(&Registry);
		FSpoutScopeLock C(&Resource);
		FSpoutScopeLock D(&Context);
	}
	TestEqual(TEXT("the main chain in order is not a violation"), Capture.Num(), 0);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSpoutLockRankViewportSend, "SpoutPlugin.LockOrder.ViewportSendChainIsInOrder", SPOUT_LOCKRANK_FLAGS)
bool FSpoutLockRankViewportSend::RunTest(const FString&)
{
	// The viewport's plain send: its slot lock is held while each name is checked with the session and the stream's
	// registry entry, resource and the native context are used.
	FSpoutMutex Slot(ESpoutLockRank::ViewportSlot);
	FSpoutMutex Session(ESpoutLockRank::Session);
	FSpoutMutex Registry(ESpoutLockRank::Registry);
	FSpoutMutex Resource(ESpoutLockRank::Resource);
	FSpoutMutex Context(ESpoutLockRank::NativeContext);

	SpoutLockRank::FScopedCapture Capture;
	{
		FSpoutScopeLock A(&Slot);
		{
			FSpoutScopeLock B(&Session);
		}
		FSpoutScopeLock C(&Registry);
		FSpoutScopeLock D(&Resource);
		FSpoutScopeLock E(&Context);
	}
	TestEqual(TEXT("the session and the stream locks taken under the viewport's slot are not a violation"), Capture.Num(), 0);

	{
		FSpoutScopeLock A(&Session);
		FSpoutScopeLock B(&Slot);
	}
	TestEqual(TEXT("the viewport's slot taken under the session is caught"), Capture.Num(), 1);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSpoutLockRankInversion, "SpoutPlugin.LockOrder.AnInversionIsCaught", SPOUT_LOCKRANK_FLAGS)
bool FSpoutLockRankInversion::RunTest(const FString&)
{
	FSpoutMutex Registry(ESpoutLockRank::Registry);
	FSpoutMutex FrameSync(ESpoutLockRank::FrameSync);

	SpoutLockRank::FScopedCapture Capture;
	{
		FSpoutScopeLock A(&FrameSync);
		FSpoutScopeLock B(&Registry);
	}
	TestEqual(TEXT("the registry taken under a frame sync lock is one violation"), Capture.Num(), 1);

	// Once both are released the thread holds nothing, so the right order passes again.
	{
		FSpoutScopeLock A(&Registry);
		FSpoutScopeLock B(&FrameSync);
	}
	TestEqual(TEXT("releasing clears what the thread holds"), Capture.Num(), 1);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSpoutLockRankRecursion, "SpoutPlugin.LockOrder.RetakingAHeldLockIsRecursion", SPOUT_LOCKRANK_FLAGS)
bool FSpoutLockRankRecursion::RunTest(const FString&)
{
	FSpoutMutex Registry(ESpoutLockRank::Registry);
	FSpoutMutex Resource(ESpoutLockRank::Resource);

	SpoutLockRank::FScopedCapture Capture;
	{
		FSpoutScopeLock A(&Registry);
		FSpoutScopeLock B(&Resource);
		// The registry is already held, so this is recursion and ordered by the first acquisition.
		FSpoutScopeLock C(&Registry);
	}
	TestEqual(TEXT("retaking a held lock is not a violation"), Capture.Num(), 0);

	{
		FSpoutScopeLock A(&Resource);
		FSpoutScopeLock B(&Resource);
	}
	{
		// Both recursive holds were released, so nothing is left behind.
		FSpoutScopeLock A(&Registry);
	}
	TestEqual(TEXT("a recursive hold is released by its matching unlocks"), Capture.Num(), 0);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSpoutLockRankSameRank, "SpoutPlugin.LockOrder.TwoLocksOfOneRankAreCaught", SPOUT_LOCKRANK_FLAGS)
bool FSpoutLockRankSameRank::RunTest(const FString&)
{
	FSpoutMutex First(ESpoutLockRank::Resource);
	FSpoutMutex Second(ESpoutLockRank::Resource);

	SpoutLockRank::FScopedCapture Capture;
	{
		FSpoutScopeLock A(&First);
		FSpoutScopeLock B(&Second);
	}
	TestEqual(TEXT("two streams' resource locks held together are a violation"), Capture.Num(), 1);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSpoutLockRankReleaseOrder, "SpoutPlugin.LockOrder.ScopesMayEndInAnyOrder", SPOUT_LOCKRANK_FLAGS)
bool FSpoutLockRankReleaseOrder::RunTest(const FString&)
{
	FSpoutMutex Registry(ESpoutLockRank::Registry);
	FSpoutMutex Resource(ESpoutLockRank::Resource);
	FSpoutMutex Context(ESpoutLockRank::NativeContext);

	SpoutLockRank::FScopedCapture Capture;
	Registry.Lock();
	Resource.Lock();
	// The lower-ranked lock is released first; the thread still holds Resource.
	Registry.Unlock();
	Context.Lock();
	Context.Unlock();
	TestEqual(TEXT("taking a higher rank after an out-of-order release passes"), Capture.Num(), 0);

	Registry.Lock();
	TestEqual(TEXT("the registry taken while Resource is still held is caught"), Capture.Num(), 1);
	Registry.Unlock();
	Resource.Unlock();
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSpoutLockRankReadWrite, "SpoutPlugin.LockOrder.ReaderWriterLocksAreRanked", SPOUT_LOCKRANK_FLAGS)
bool FSpoutLockRankReadWrite::RunTest(const FString&)
{
	FSpoutRWLock Extras(ESpoutLockRank::SenderExtras);
	FSpoutMutex Registry(ESpoutLockRank::Registry);

	SpoutLockRank::FScopedCapture Capture;
	{
		FSpoutRWScopeLock Read(Extras, SLT_ReadOnly);
	}
	{
		FSpoutRWScopeLock Write(Extras, SLT_Write);
	}
	TestEqual(TEXT("a leaf lock on its own passes"), Capture.Num(), 0);

	{
		FSpoutRWScopeLock Read(Extras, SLT_ReadOnly);
		FSpoutScopeLock Inner(&Registry);
	}
	TestEqual(TEXT("the registry taken under a leaf is caught"), Capture.Num(), 1);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSpoutLockRankNames, "SpoutPlugin.LockOrder.EveryRankHasAName", SPOUT_LOCKRANK_FLAGS)
bool FSpoutLockRankNames::RunTest(const FString&)
{
	// A rank added without a name would print "Unknown" in the report that has to identify it.
	TSet<FString> Seen;
	for (uint32 Index = 0; Index < uint32(ESpoutLockRank::Count); ++Index)
	{
		const FString Name = SpoutLockRank::GetName(ESpoutLockRank(Index));
		TestNotEqual(*FString::Printf(TEXT("rank %u has a name"), Index), Name, FString(TEXT("Unknown")));
		TestFalse(*FString::Printf(TEXT("rank name %s is unique"), *Name), Seen.Contains(Name));
		Seen.Add(Name);
	}
	return true;
}

#endif
#endif
