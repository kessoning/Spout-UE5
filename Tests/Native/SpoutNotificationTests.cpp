// Copyright (c) 2026 Giovanni Muzio (Kesson)
// SPDX-License-Identifier: MIT
//
// Native tests of the receive-side notification state (SpoutNotificationState.h), compiled from the
// plugin's own header without Unreal.
//
//   part 1  every transition of the notification state, with expectations written by hand
//   part 2  the bundled Spout.dll: the public calls the plugin uses behave as part 1 assumes, also
//           while another receiver reads the same sender as fast as it can
//
// Part 2 needs frame counting enabled on this machine (the Spout default). When it is off the
// part is reported as skipped and the process exits with 2, so a skip is never read as a pass.
#include <windows.h>
#include <d3d11.h>
#include "SpoutDX/SpoutFrameCount.h"
#include "SpoutNotificationState.h"
#include <atomic>
#include <cstdio>
#include <iostream>
#include <string>
#include <thread>
#include <vector>
#pragma comment(lib, "winmm.lib")

static int Failures = 0;
static int Checks = 0;
static void Check(bool Value, const char* Message)
{
	++Checks;
	if (!Value) { std::cout << "FAIL " << Message << std::endl; ++Failures; }
}
template <typename T, typename U>
static void Equal(T Actual, U Expected, const char* Message)
{
	++Checks;
	if (!(Actual == static_cast<T>(Expected)))
	{
		std::cout << "FAIL " << Message << ": got " << Actual << ", expected " << Expected << std::endl;
		++Failures;
	}
}

using FState = FSpoutNotificationState;
static const std::int64_t None = FSpoutNotificationState::NoCount;

// ------------------------------------------------------------------------------------------------
// Part 1: the notification state. The SDK's answer (new?) is given by hand.
// ------------------------------------------------------------------------------------------------
static void StateLatch()
{
	FState S;
	Check(!S.IsOwed(), "nothing is owed at the start");
	Check(!S.BeginAttempt(false), "a read that finds nothing new owes nothing");
	Check(S.BeginAttempt(true), "a new notification is owed");
	Check(S.BeginAttempt(false), "it stays owed on the next read (access was refused, say)");
	Check(S.BeginAttempt(false), "and on the one after");
	Check(S.CompleteTransfer(), "the completed copy is a delivery");
	Check(!S.IsOwed(), "completion clears owed");
	Check(!S.BeginAttempt(false), "nothing is owed after it");
	Equal(S.GetNotifications(), 1, "one notification");
	Equal(S.GetCopies(), 1, "one copy");
	// A second notification while a transfer is owed is the same transfer: the copy holds the newest image.
	S.BeginAttempt(true);
	Check(S.BeginAttempt(true), "still one owed transfer");
	Check(S.CompleteTransfer(), "delivered once");
	Check(!S.BeginAttempt(false), "and nothing is owed after it");
	Equal(S.GetNotifications(), 3, "every notification is counted");
	Equal(S.GetCopies(), 2, "two copies");
}

static void StateFailuresKeepOwed()
{
	FState S;
	Check(S.BeginAttempt(true), "owed");
	// Access refused: nothing else is called. The next attempt still owes it, with or without news.
	Check(S.BeginAttempt(false), "after a refused access the frame is still owed");
	// Access granted, and the copy or its completion fails: CompleteTransfer is not called.
	Check(S.IsOwed(), "a failed copy clears nothing");
	Check(S.BeginAttempt(false), "still owed on the next attempt, without a new notification");
	Check(S.CompleteTransfer(), "the retry completes and delivers");
	Check(!S.IsOwed(), "and only then is nothing owed");
	Equal(S.GetCopies(), 1, "one copy, however many attempts it took");
}

static void StateCpuOrder()
{
	// CPU path: the staging copy under access, the release, then the map and the upload, and only
	// then the completion. A publication made after the read is not known to this state at all; the
	// SDK reports it at the next read.
	FState S;
	S.BeginAttempt(true);
	// ... access is released here; the sender publishes; the map fails: no completion.
	Check(S.BeginAttempt(true), "the publication made after the release is new at the next read");
	Check(S.CompleteTransfer(), "the retry delivers");
	// The same with a successful map: completion after the release, then the next publication is new.
	S.BeginAttempt(true);
	Check(S.CompleteTransfer(), "completion after the release delivers");
	Check(S.BeginAttempt(true), "a publication after the release is not consumed by that completion");
}

static void StateCountUnavailable()
{
	// Counting off, absent, or a sender that never publishes a count: the SDK answers "new" to every
	// read, and every attempt copies and delivers.
	FState S;
	for (int I = 0; I < 5; ++I)
	{
		Check(S.BeginAttempt(true), "without a count every read is owed");
		Check(S.CompleteTransfer(), "every copy is a delivery");
	}
	Equal(S.GetCopies(), 5, "five reads, five copies");
}

static void StateForcedFrameAndReopen()
{
	FState S;
	S.BeginAttempt(true);
	S.CompleteTransfer();
	// A forced current frame (a new shared texture): owed whatever the SDK says.
	S.RequestCurrentFrame();
	Check(S.IsOwed(), "a forced current frame is owed");
	Check(S.BeginAttempt(false), "and stays owed through a read that finds nothing new");
	Check(S.CompleteTransfer(), "delivered without a notification");
	Equal(S.GetCurrentFrameRequests(), 1, "one forced frame counted");
	Check(!S.BeginAttempt(false), "then nothing is owed");
	// A forced frame that fails to copy is still owed afterwards.
	S.RequestCurrentFrame();
	S.BeginAttempt(false); // the copy fails
	Check(S.BeginAttempt(false), "a forced frame whose copy failed is retried");
	Check(S.CompleteTransfer(), "and delivered");
	// Close and open: a frame owed at the close is not delivered.
	S.BeginAttempt(true);
	Check(S.IsOwed(), "owed before the close");
	S.Reset();
	Check(!S.IsOwed(), "the close drops the owed frame");
	Check(!S.CompleteTransfer(), "a completion arriving after the close is not a delivery");
	Check(!S.BeginAttempt(false), "after the open nothing is owed");
	Check(S.BeginAttempt(true), "the first notification after the open is owed");
	Check(S.CompleteTransfer(), "and its copy is a delivery");
}

// A long random schedule against a reference that knows the truth: every publication made before
// a completed copy must have been delivered by that copy or a later one, whatever the failures and
// transients in between. "Delivered" here means CompleteTransfer returned true after the publication.
static void StateRandomSchedule()
{
	std::uint32_t Seed = 12345;
	auto Next = [&Seed]() { Seed = Seed * 1664525u + 1013904223u; return Seed >> 8; };
	FState S;
	std::int64_t True = 100, SdkLast = 0, LastCopied = 0;
	int Undelivered = 0, Completed = 0, Transients = 0;
	// The SDK's GetNewFrame on a visible count: new when it differs from the last one it saw.
	auto SdkNew = [&SdkLast](std::int64_t Visible) { const bool bNew = Visible != SdkLast; SdkLast = Visible; return bNew; };
	for (int Frame = 0; Frame < 200000; ++Frame)
	{
		if (Next() % 100 < 55) ++True;                       // the sender publishes between attempts
		const bool bTransient = Next() % 1000 < 3;           // another receiver's read hides the newest count
		Transients += bTransient;
		if (!S.BeginAttempt(SdkNew(True - (bTransient ? 1 : 0)))) continue;
		if (Next() % 100 < 4) continue;                      // access refused
		if (Next() % 100 < 30) ++True;                       // published between the read and the access: in the copy
		const std::int64_t Image = True;                     // what the copy holds
		if (Next() % 100 < 3) continue;                      // the copy or its completion failed
		const bool bDelivered = S.CompleteTransfer();
		++Completed;
		if (!bDelivered) ++Undelivered;                      // a completed copy that was not delivered
		LastCopied = Image;
	}
	Equal(Undelivered, 0, "random schedule: every completed copy was delivered");
	Check(Completed > 100000 && Transients > 300, "random schedule: copies and transients both occurred");
	// Drain: with no further publication, the receiver must reach the newest image and then go quiet.
	for (int K = 0; K < 4; ++K)
	{
		if (!S.BeginAttempt(SdkNew(True))) continue;
		S.CompleteTransfer();
		LastCopied = True;
	}
	Equal(LastCopied, True, "random schedule: the newest publication was copied in the end");
	Check(!S.BeginAttempt(SdkNew(True)), "random schedule: then nothing more is transferred");
}

// ------------------------------------------------------------------------------------------------
// Part 2: the bundled SDK, through its public calls only.
// ------------------------------------------------------------------------------------------------
static std::int64_t PublicCount(spoutFrameCount& Receiver)
{
	if (!Receiver.IsFrameCountEnabled()) return None;
	const long Count = Receiver.GetSenderFrame();
	return Count > 0 ? Count : None;
}

static int SdkTests()
{
	char Name[128];
	std::snprintf(Name, sizeof(Name), "SpoutNotifyTest_%lu_%llu", GetCurrentProcessId(), static_cast<unsigned long long>(GetTickCount64()));
	spoutFrameCount Sender, Receiver;
	Sender.EnableFrameCount(Name);
	Receiver.EnableFrameCount(Name);
	if (!Receiver.IsFrameCountEnabled() || !Sender.IsFrameCountEnabled())
	{
		std::cout << "SKIPPED part 2: frame counting is disabled on this machine (SpoutSettings)" << std::endl;
		return 2;
	}

	// Before any publication the SDK answers "new" to every read and the count is zero: no count.
	Check(Receiver.GetNewFrame(), "sdk: before any publication a read is new");
	Check(Receiver.GetNewFrame(), "sdk: and so is the next one");
	Equal(Receiver.GetSenderFrame(), 0L, "sdk: with a count of zero");
	Equal(PublicCount(Receiver), None, "sdk: which the plugin takes as no count");

	// The state driven by the real calls: one publication, one notification, one copy.
	FState S;
	Sender.SetNewFrame();
	bool bNew = Receiver.GetNewFrame();
	Check(bNew, "sdk: a publication is new");
	Equal(Receiver.GetSenderFrame(), 1L, "sdk: the count after the first publication is 1");
	Check(S.BeginAttempt(bNew), "sdk: owed");
	Check(S.CompleteTransfer(), "sdk: delivered");
	bNew = Receiver.GetNewFrame();
	Check(!bNew && !S.BeginAttempt(bNew), "sdk: the next read is quiet");

	// Published again before access is taken: the copy holds it, and the SDK still reports it new at
	// the next read, so it is copied once more. A duplicate copy, never a lost publication.
	Sender.SetNewFrame();                                   // 2
	bNew = Receiver.GetNewFrame();
	Check(S.BeginAttempt(bNew), "sdk: 2 is owed");
	Sender.SetNewFrame();                                   // 3, before access is taken
	Check(S.CompleteTransfer(), "sdk: the copy holding 3 is delivered");
	bNew = Receiver.GetNewFrame();
	Check(bNew, "sdk: the publication made after the read is new at the next read");
	Equal(Receiver.GetSenderFrame(), 3L, "sdk: with count 3");
	Check(S.BeginAttempt(bNew) && S.CompleteTransfer(), "sdk: and copied again");

	// A refused access: the next read finds nothing new and the frame is still owed.
	Sender.SetNewFrame();                                   // 4
	Check(S.BeginAttempt(Receiver.GetNewFrame()), "sdk: 4 is owed");
	bNew = Receiver.GetNewFrame();
	Check(!bNew && S.BeginAttempt(bNew), "sdk: after a refused access it is still owed, without a new notification");
	Check(S.CompleteTransfer(), "sdk: and the retry delivers it");

	// Another receiver reading the same sender, in its own SDK object. Each of its reads lowers the
	// semaphore for an instant. First as fast as it can: the count is then one low for most of the
	// time, which no real receiver does, and which shows what the count is worth as an identity.
	// With no publication at all, this receiver's reads must see the true count or one below it and
	// nothing else.
	std::atomic<bool> bStop{false};
	std::atomic<int> PauseMicroseconds{0};
	std::atomic<long long> ForeignReads{0};
	std::thread Foreign([&]()
	{
		spoutFrameCount Other;
		Other.EnableFrameCount(Name);
		LARGE_INTEGER Frequency, Now, Until;
		QueryPerformanceFrequency(&Frequency);
		while (!bStop.load(std::memory_order_relaxed))
		{
			Other.GetNewFrame();
			ForeignReads.fetch_add(1, std::memory_order_relaxed);
			const int Pause = PauseMicroseconds.load(std::memory_order_relaxed);
			if (Pause > 0)
			{
				QueryPerformanceCounter(&Now);
				Until.QuadPart = Now.QuadPart + Frequency.QuadPart * Pause / 1000000;
				do { YieldProcessor(); QueryPerformanceCounter(&Now); } while (Now.QuadPart < Until.QuadPart);
			}
		}
		Other.CleanupFrameCount();
	});
	while (ForeignReads.load() < 1000) Sleep(1);
	const long TrueCount = 4;
	long long OneLow = 0, Wrong = 0;
	const int QuietPolls = 400000;
	for (int I = 0; I < QuietPolls; ++I)
	{
		Receiver.GetNewFrame();
		const long Count = Receiver.GetSenderFrame();
		if (Count == TrueCount - 1) ++OneLow;
		else if (Count != TrueCount) ++Wrong;
	}
	Equal(Wrong, 0LL, "sdk: beside another receiver a read sees the true count or one below it, nothing else");
	std::cout << "INFO beside a receiver reading as fast as it can, the count was one low in " << OneLow << " of " << QuietPolls << " reads ("
		<< ForeignReads.load() << " foreign reads so far)" << std::endl;
	Check(OneLow > 0, "sdk: the one-low count was actually exercised");

	// The other receiver now reads every 50 microseconds: still far more often than any real one
	// (the fastest known polls at 1 kHz), and the count is one low for a small part of the time.
	// With publications, every one of them must become owed, and every copy is delivered. A read can
	// be hidden by the other receiver's read for as long as that receiver sits between its wait and
	// its release (longer than an instant if it is descheduled there). That delay belongs to the
	// SDK's protocol and is reported, not judged; what is judged is that the publication is noticed
	// as soon as the count shows it, and never lost.
	PauseMicroseconds = 50;
	Sleep(20);
	long long OneLowPaced = 0;
	for (int I = 0; I < 200000; ++I)
	{
		Receiver.GetNewFrame();
		if (Receiver.GetSenderFrame() == TrueCount - 1) ++OneLowPaced;
	}
	std::cout << "INFO beside a receiver reading every 50 us, the count was one low in " << OneLowPaced << " of 200000 reads" << std::endl;
	FState R;
	if (R.BeginAttempt(Receiver.GetNewFrame())) R.CompleteTransfer();
	int Late = 0, Lost = 0, Undelivered = 0, MissedAfterVisible = 0;
	double LongestHiddenMs = 0.0;
	LARGE_INTEGER Frequency, Begin, Now;
	QueryPerformanceFrequency(&Frequency);
	const int Publications = 100000;
	long Expected = TrueCount;
	for (int I = 0; I < Publications; ++I)
	{
		Sender.SetNewFrame();
		++Expected;
		QueryPerformanceCounter(&Begin);
		int Attempts = 0;
		bool bOwed = false;
		double HiddenMs = 0.0;
		while (!bOwed && HiddenMs < 1000.0)
		{
			bNew = Receiver.GetNewFrame();
			const long Seen = Receiver.GetSenderFrame();
			bOwed = R.BeginAttempt(bNew);
			++Attempts;
			// The publication is visible when the count reads as the number of publications so far.
			// A read that sees that and is still not owed would be a notification lost by this code.
			if (!bOwed && Seen == Expected && Attempts == 1) ++MissedAfterVisible;
			QueryPerformanceCounter(&Now);
			HiddenMs = 1000.0 * double(Now.QuadPart - Begin.QuadPart) / double(Frequency.QuadPart);
		}
		if (!bOwed) { ++Lost; continue; }
		if (Attempts > 1) { ++Late; if (HiddenMs > LongestHiddenMs) LongestHiddenMs = HiddenMs; }
		if (!R.CompleteTransfer()) ++Undelivered;
	}
	bStop = true;
	Foreign.join();
	Equal(Lost, 0, "sdk: beside a receiver reading every 50 us no publication is lost");
	Equal(MissedAfterVisible, 0, "sdk: a first read that sees the new count is always owed");
	Equal(Undelivered, 0, "sdk: and every copy is delivered");
	std::cout << "INFO " << Late << " of " << Publications << " publications were hidden from the first read by the other receiver's read; the longest stayed hidden for "
		<< LongestHiddenMs << " ms" << std::endl;
	Equal(Receiver.GetSenderFrame() >= TrueCount + Publications - 1, true, "sdk: the count ends at the number of publications (or one below, for an instant)");

	// Close and open, as FSpoutFrameSync does it (CleanupFrameCount, then EnableFrameCount): the SDK
	// object starts again, so the first read after the open is new although nothing was published,
	// and the count is still the sender's.
	Receiver.GetNewFrame();
	Check(!Receiver.GetNewFrame(), "sdk: before the reopen a second read is not new");
	const long CountBeforeReopen = Receiver.GetSenderFrame();
	Receiver.CleanupFrameCount();
	Equal(Receiver.GetSenderFrame(), 0L, "sdk: after the cleanup the object's count is zero");
	Receiver.EnableFrameCount(Name);
	Check(Receiver.GetNewFrame(), "sdk: the first read after the reopen is new");
	Equal(Receiver.GetSenderFrame(), CountBeforeReopen, "sdk: with the sender's count, which the semaphore kept");
	Check(!Receiver.GetNewFrame(), "sdk: and only once");

	// Counting switched off for this object: every read is new and there is no count.
	Receiver.DisableFrameCount();
	Check(Receiver.GetNewFrame() && Receiver.GetNewFrame(), "sdk: with counting disabled every read is new");
	Check(!Receiver.IsFrameCountEnabled(), "sdk: and the SDK says counting is off");
	Equal(PublicCount(Receiver), None, "sdk: so the plugin has no count");
	Sender.CleanupFrameCount();
	Receiver.CleanupFrameCount();
	return 0;
}

int main()
{
	StateLatch();
	StateFailuresKeepOwed();
	StateCpuOrder();
	StateCountUnavailable();
	StateForcedFrameAndReopen();
	StateRandomSchedule();
	const int AfterState = Checks;
	const int Skipped = SdkTests();
	std::cout << "notification state checks " << AfterState << ", SDK checks " << (Checks - AfterState)
		<< ", failures " << Failures << std::endl;
	if (Failures) return 1;
	return Skipped;
}
