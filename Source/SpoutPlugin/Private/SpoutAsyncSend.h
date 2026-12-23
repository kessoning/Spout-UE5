// Copyright (c) 2026 Giovanni Muzio (Kesson)
// SPDX-License-Identifier: MIT
// Spout plugin for Unreal Engine 5 - https://github.com/kessoning/Spout-UE5

/**
 * The asynchronous render-target sender: how every render-target send is published. Only an entry whose stream could
 * not start uses the synchronous shared-slot send instead (SpoutSender.cpp), as every viewport send does.
 *
 * On the shared-slot path, each render-target sender entry gets one stream: a worker thread and slot
 * sets of two slots per source identity. The render thread only queues Unreal's copy of the source into a free slot
 * and the filled-fence signal, dispatches them (see below), and hands the frame to the worker; it never waits and never takes
 * Spout's access. The worker waits for the fill (bounded), installs the entry's shared texture and registration for
 * the frame's identity, takes the name's access in attempts of r.Spout.AccessWaitMs, copies the slot into the shared
 * texture on the native device, waits until that copy is proven finished (fence, the event query after a failed
 * signal, or the native device's removal: never a wall-clock release), announces the frame and gives access back.
 *
 * Ownership: the render thread records Unreal's work only; the worker reads Unreal's fences only on the CPU
 * and never queues a wait on Unreal's queue. The worker is the only thread that uses the entry's shared texture,
 * registration, FrameSync access and announcement while the stream exists. Spout's named mutex is taken and given back
 * by the worker thread. The native context lock is held for one copy, signal and flush, or one query.
 *
 * Fills queued during a world's tick are collected and handed to the GPU together right after it: the native copies the
 * workers then make follow each other instead of interrupting Unreal's frame once per sender, which costs the GPU a
 * switch between the two devices each time. A send outside a world's tick, or with no other sender alive, is
 * dispatched at once, and so is everything collected before it. A flush dispatches what is collected before it waits.
 * So do a new stream's creation, which lets a sender closed earlier in the tick give its name back first, and a second
 * send of a name whose fill is still collected. A collected fill holds its entry, so the entry's stream cannot be
 * stopped before the fill is on its way.
 *
 * Every accepted frame ends in one outcome (SpoutSendRing.h): Published, Superseded (a newer frame was ready before it
 * made any access attempt), AccessAbandoned (a failed attempt, then a newer ready frame, 100 ms after it was ready, or
 * a flush or stop that allows one attempt), or a failure. Frames end, and are announced, in acceptance order.
 *
 * Who waits:
 *   FlushRenderingCommands  the game thread, at OnFlushRenderingCommandsEnd: every frame accepted before it is
 *                           resolved, owed frames with one access attempt (ResolveAllOwed)
 *   close                   the thread that drops the entry's last reference (Stop): owed frames resolved with one
 *                           attempt each, frames that still need an installation fail, then the worker is joined
 *   session stop            the flush step, then the entries' destruction (nothing owed by then)
 * The only unbounded class is a drain's proof (as on the synchronous send): a GPU that stalls without a removal
 * keeps the access, the flush, the close and the stop waiting; a warning says so every 5 s.
 *
 * The render thread does not wait for the worker, with two exceptions:
 *   - while the worker installs a new identity (the first frame, a resize: shared-texture creation, FrameSync's open,
 *     the registration) it holds the session lock (FSpoutSession::ExecuteIfCurrent), so the render thread's token
 *     checks of every stream, and the game thread's OpenStream, wait for that installation; bounded by it. On the
 *     synchronous send the render thread spends that time installing.
 *   - a Close (FSpoutSender::Close removes the entry without a flush) while a send command or a collected fill still
 *     holds the entry makes that reference the last one, so Stop runs on the render thread: it waits for the stream's owed frames,
 *     one access attempt each (the fill, already dispatched, at most 1 s; no installation, the token being stale; the
 *     drain's proof, unbounded only on a GPU that stalls without a removal), as the synchronous send's render thread
 *     waits for its own frame. Several senders closed in one tick are stopped one after another.
 *
 * Lock order: the entry's ResourceMutex (installation) and FSpoutFrameSync's lock (access) are taken by the worker
 * one at a time, never with the stream's state lock. The state lock is held for one bookkeeping call, never across a
 * graphics call, another plugin lock or a wait; within it the outcome log's queue lock (a leaf, held to append one
 * row) may be taken. The process's list of streams is a leaf too.
 *
 * One name, one source: while an entry's asynchronous sender exists, a synchronous send to the same name (the
 * viewport sender) is refused with a warning instead of running beside the worker.
 *
 * Lifetime: the stream is shared (the flush hook pins it while it resolves owed frames) and keeps a reference to its
 * entry, which the worker uses. The entry's destructor stops the stream, joining the worker, before any of the
 * entry's members goes; a stream pinned past that point owes nothing (its ring is empty) and its own destructor does
 * not touch the entry.
 *
 * Memory: each slot set reserves two frames against r.Spout.MaxRetainedMiB (the shared texture keeps its own two);
 * a set given up when its identity changes keeps its reservation until FSpoutGpuRetirement releases it. A refused
 * reservation makes that send Not accepted (budget) and is tried again on the next send.
 *
 * Development outcome log (r.Spout.Dev.AsyncSend.OutcomeLog <path>, empty by default): one CSV row per accepted frame
 * when it is resolved (stream, stream object, slot set, frame, the originating send's game frame and QPC, the render
 * frame, the QPC of acceptance, readiness, first attempt, access and resolution, outcome, attempts), one per send that
 * was not accepted, one when a stream starts and one summary when it stops, so that the rows can be reconciled with the
 * counters. Written by its own thread; no file work on the render thread or a worker.
 */
#pragma once

#include "CoreMinimal.h"
#include "SpoutLockRank.h"
#include "HAL/Runnable.h"
#include "SpoutLogThrottle.h"
#include "SpoutSendRing.h"
#include "SpoutSession.h"
#include <atomic>

#if PLATFORM_WINDOWS
#include "RHI.h"
#include "RHIResources.h"
#include "SpoutRHIState.h"
#include "SpoutSlotRules.h"
#include "SpoutSenderExtras.h"
#include "Windows/AllowWindowsPlatformTypes.h"
#include "Windows/WindowsHWrapper.h"
#include <d3d11_4.h>
#include "Windows/HideWindowsPlatformTypes.h"

class FRunnableThread;
class FRHICommandListImmediate;
class FSpoutSenderEntry;
class FSpoutResourceReservation;
class FEvent;

/**
 * Where a send came from and what it carries besides its texture. Tick and Qpc feed the development outcome log: the
 * game frame and QPC of its SpoutSender call. Extras are published with the frame (SpoutSenderExtras.h).
 */
struct FSpoutSendOrigin
{
	int64 Tick = -1;   // GFrameCounter on the game thread at the call; -1 when unknown
	uint64 Qpc = 0;    // FPlatformTime::Cycles64() at the call (the QPC on Windows); 0 when unknown
	bool bCollectFill = false; // sent during a world's tick: its fill may be dispatched with the tick's other fills
	FSpoutSendExtras Extras;
};

/** A stream's counters, read on any thread (a snapshot under the state lock). Internal: no public fields. */
struct FSpoutAsyncSendStats
{
	int64 Accepted = 0;
	int64 NotAccepted[static_cast<int>(SpoutSendRing::ENotAccepted::Count)] = {};
	int64 Outcomes[static_cast<int>(SpoutSendRing::EOutcome::Count)] = {};
	/**
	 * Of Outcomes, counted apart: frames resolved while a flush (FlushRenderingCommands, a session stop's flush step
	 * included) or the stream's stop (close, the entry's destruction) allowed them one access attempt only.
	 */
	int64 FlushOutcomes[static_cast<int>(SpoutSendRing::EOutcome::Count)] = {};
	int64 StopOutcomes[static_cast<int>(SpoutSendRing::EOutcome::Count)] = {};
	int64 InFlight = 0;
	/** Access attempts the worker made, and those that did not get access (each one also counts in AccessMisses). */
	int64 Attempts = 0;
	int64 FailedAttempts = 0;
	int64 RuleViolations = 0;
	int64 SetsCreated = 0;
	int64 SetsRetired = 0;
	/** Published frames: acceptance to announcement, and first access attempt to access, in milliseconds. */
	double PublishLatencyMsSum = 0.0;
	double PublishLatencyMsMax = 0.0;
	double AccessWaitMsSum = 0.0;
	double AccessWaitMsMax = 0.0;

	int64 Published() const { return Outcomes[static_cast<int>(SpoutSendRing::EOutcome::Published)]; }
	int64 Superseded() const { return Outcomes[static_cast<int>(SpoutSendRing::EOutcome::Superseded)]; }
	int64 AccessAbandoned() const { return Outcomes[static_cast<int>(SpoutSendRing::EOutcome::AccessAbandoned)]; }
	int64 Failed() const { return FailedIn(Outcomes); }
	/** The failures of one of the outcome arrays above. */
	static int64 FailedIn(const int64 (&In)[static_cast<int>(SpoutSendRing::EOutcome::Count)])
	{
		int64 N = 0;
		for (int32 I = static_cast<int32>(SpoutSendRing::EOutcome::FailedFill); I < static_cast<int32>(SpoutSendRing::EOutcome::Count); ++I) N += In[I];
		return N;
	}
};

class FSpoutAsyncSendStream final : public FRunnable
{
public:
	/** A source identity: one slot set each. */
	struct FIdentity
	{
		uint32 Width = 0;
		uint32 Height = 0;
		DXGI_FORMAT Format = DXGI_FORMAT_UNKNOWN; // the shared texture's format, as the synchronous slot send uses
		EPixelFormat PixelFormat = PF_Unknown;
		bool operator==(const FIdentity& O) const { return Width == O.Width && Height == O.Height && Format == O.Format && PixelFormat == O.PixelFormat; }
		bool operator!=(const FIdentity& O) const { return !(*this == O); }
	};

	/**
	 * The worker's installation of the entry's shared texture and registration for an identity, provided by
	 * SpoutSender.cpp: under FSpoutSession::ExecuteIfCurrent(Token), EnsureSharedSenderTexture, then the texture if the
	 * registration is active. False (and OutTexture null) when the token is no longer current or it failed.
	 */
	using FInstaller = TFunction<bool(FSpoutSenderEntry& Entry, const FSpoutStreamToken& Token, const FIdentity& Identity, TRefCountPtr<ID3D11Texture2D>& OutTexture)>;

	static constexpr int32 SlotsPerSet = 2;
	/** Bound of the worker's wait for a fill, from its dispatch (as FSpoutSlotSend::FilledTimeoutMs). */
	static constexpr uint32 FilledTimeoutMs = 1000;
	/** A ready frame that made a failed access attempt is abandoned this long after it became ready. */
	static constexpr double AccessDeadlineSeconds = 0.1;

	/**
	 * Render thread. A stream for Entry, with its worker running, or null and why (the entry then uses the synchronous
	 * send for its life, and says so once). Entry must outlive the stream: its destructor calls Stop first.
	 */
	static TSharedPtr<FSpoutAsyncSendStream, ESPMode::ThreadSafe> Create(FSpoutSenderEntry& Entry, FInstaller Installer, FString& OutWhy);

	/** Stop must have run (the entry's destructor calls it). */
	virtual ~FSpoutAsyncSendStream() override;

	/**
	 * Render thread. One render-target send: queues the copy of Source into a free slot on RHICmdList and collects its
	 * fill signal, or queues nothing (Not accepted, counted). The signal is dispatched and the frame handed to the worker
	 * at once, or with the other fills of the world's tick (Origin.bCollectFill). Never waits. Holder is the entry this
	 * stream belongs to. Bracket gives the source's states, as for the synchronous send.
	 */
	void Send(const TSharedPtr<FSpoutSenderEntry>& Holder, const FSpoutStreamToken& Token, FRHICommandListImmediate& RHICmdList, FRHITexture* Source, const SpoutRHIState::FCopyBracket& Bracket, const FIdentity& Identity,
		const FSpoutSendOrigin& Origin = FSpoutSendOrigin());

	/**
	 * Any thread but the worker, once no render command can call Send any more (the entry's last reference is being
	 * dropped). Accepts nothing more, resolves every owed frame (one access attempt each, no installation), joins the
	 * worker and retires every slot set with its outstanding work. Waits as listed under "Who waits" in the file comment.
	 * Idempotent.
	 */
	void Stop();

	/**
	 * Game thread, at the end of a flush: frames accepted so far get one access attempt and the worker is woken. False
	 * when nothing is owed; otherwise OutUpTo is what WaitResolved then waits for.
	 */
	bool BeginResolveOwed(uint64& OutUpTo);
	/** Game thread: returns once every frame up to UpTo is resolved, woken by the worker as it resolves frames. */
	void WaitResolved(uint64 UpTo);

	FSpoutAsyncSendStats GetStats() const;
	bool HasFailed() const { return bFailed.load(); }
	/** Whether Stop has run (the stream accepts nothing more and its worker was joined, or is being joined). */
	bool IsStopped() const { return bStopped.load(); }
	FString GetFailure() const;

	/** Stream objects alive in the process. */
	static int32 GetLiveStreams();

	/**
	 * The flush hook (game thread): BeginResolveOwed on every live stream first, so all workers run at once, then
	 * WaitResolved on each.
	 */
	static void ResolveAllOwed();
	/**
	 * Game thread, for a send being queued: whether its fill may be collected, which is so during a world's tick. The
	 * tick's end then dispatches what was collected.
	 */
	static bool CollectFillsOfThisTick();
	/** Render thread: signals every collected fill, dispatches them together and wakes their workers. */
	static void DispatchCollectedFills(FRHICommandListImmediate& RHICmdList);
	/** Module startup and shutdown (game thread). */
	static void RegisterHooks();
	static void UnregisterHooks();
	/** Writes the outcome log's queued rows now (tests). */
	static void FlushOutcomeLog();

private:
	struct FSet;
	struct FWork;

	/** Render thread: frame Id's fill is on its way to the GPU; wakes the worker. */
	void FillDispatched(uint64 Id);

	/** A frame's timestamps for the outcome log (state lock): one per unresolved frame, in acceptance order. */
	struct FFrameTrace
	{
		uint64 Id = 0;
		FSpoutSendOrigin Origin;
		uint64 RenderFrame = 0;
		uint64 AcceptQpc = 0;
		uint64 ReadyQpc = 0;
		uint64 FirstAttemptQpc = 0;
		uint64 AcquiredQpc = 0;
		uint64 PublishQpc = 0;
		double DispatchedAt = -1.0; // FPlatformTime::Seconds() when its fill was dispatched; negative while collected
		int32 Attempts = 0;
	};
	/** State lock: the trace of frame Id, or null. */
	FFrameTrace* FindTraceLocked(uint64 Id);
	/** State lock: resolves the oldest frame (Ring.Resolve) and writes its outcome row. */
	bool ResolveLocked(uint64 Id, SpoutSendRing::EOutcome Outcome);
	/** State lock: counts a send that was not accepted and writes its row. */
	void NotAcceptedLocked(SpoutSendRing::ENotAccepted Why, const FSpoutSendOrigin& Origin);

	FSpoutAsyncSendStream(FSpoutSenderEntry& InEntry, FInstaller InInstaller);
	bool Initialize(FString& OutWhy);

	// FRunnable
	virtual uint32 Run() override;

	/** Worker: one step for the oldest frame. False when there was nothing to do. */
	bool Step();
	void WaitForFill(const FWork& W);
	void WorkReady(const FWork& W);
	/** Worker: the oldest frame ends with Outcome; retires sets nothing uses any more. */
	void ResolveOldest(uint64 Id, SpoutSendRing::EOutcome Outcome);
	/** Worker: the stream stops for good: every frame owed is resolved failed. */
	void FailStream(const FString& Why, SpoutSendRing::EOutcome OwedOutcome);
	/** State lock held: moves out the sets that are not current and that no frame uses. */
	void TakeUnusedSetsLocked(TArray<TSharedPtr<FSet, ESPMode::ThreadSafe>>& Out);
	void RetireSets(TArray<TSharedPtr<FSet, ESPMode::ThreadSafe>>& Sets);
	TSharedPtr<FSet, ESPMode::ThreadSafe> FindSetLocked(uint64 Generation) const;
	TSharedPtr<FSet, ESPMode::ThreadSafe> CreateSet(const FIdentity& Identity, FString& OutWhy, bool& bOutBudget);
	void LogSummary() const;

	FSpoutSenderEntry& Entry;
	const FInstaller Installer;
	const FString What;
	/** Never reused in the process: tells stream objects of one name apart in the outcome log. */
	const uint64 StreamObject;
	/** The stream's name, quoted for the outcome log's rows. */
	const FString LogName;

	mutable FSpoutMutex StateMutex{ESpoutLockRank::AsyncSendState};
	SpoutSendRing::FRing Ring{SlotsPerSet};
	TArray<FFrameTrace> Traces;
	TArray<TSharedPtr<FSet, ESPMode::ThreadSafe>> Sets;
	FSpoutStreamToken Token;
	bool bStopRequested = false;
	// Counters beside the ring's (state lock).
	int64 SetsCreated = 0;
	int64 SetsRetired = 0;
	double PublishLatencyMsSum = 0.0, PublishLatencyMsMax = 0.0, AccessWaitMsSum = 0.0, AccessWaitMsMax = 0.0;
	/** First attempt time of the oldest frame (worker only). */
	double FirstAttemptAt = -1.0;
	uint64 FirstAttemptFor = 0;

	// Render thread only: a set could not be created for this identity (not the budget); not retried until it changes.
	FIdentity RefusedFor;
	// State lock: after a failed installation, frames are not accepted before NextInstallProbe (a back-off from 10 ms
	// to 1 s); a new identity or a successful installation resets it.
	double NextInstallProbe = 0.0;
	double InstallBackoff = 0.01;

	// Worker only.
	FSpoutLogThrottle AccessLogThrottle;
	FSpoutLogThrottle FillLogThrottle;

	std::atomic<bool> bFailed{false};
	/** The outcome of frames that end because the stream failed (FailedRemoved, or FailedFill for Unreal's device). */
	std::atomic<uint8> FailedOutcome{static_cast<uint8>(SpoutSendRing::EOutcome::FailedRemoved)};
	mutable FSpoutMutex FailureMutex{ESpoutLockRank::AsyncSendFailure};
	FString Failure;
	std::atomic<bool> bStopped{false};

	FEvent* WorkEvent = nullptr;
	/** Triggered by the worker each time it resolves a frame; waited on by WaitResolved. */
	FEvent* ResolvedEvent = nullptr;
	FRunnableThread* Thread = nullptr;
	double CreatedAt = 0.0;
};

/** Internal accessor (no public fields): the counters of Name's render-target sender stream. False without one. */
bool SpoutGetAsyncSendStats(const FName& Name, FSpoutAsyncSendStats& Out);

/**
 * Render thread (SpoutSender.cpp). One name, one source: true when Entry belongs to its asynchronous sender, so a
 * synchronous send to it (the viewport sender) is refused; counted in Entry.RefusedSynchronousSends and warned about at
 * most once per 5 s (Entry.RefusedSendLogThrottle).
 */
bool SpoutAsyncSendRefusesSynchronousSend(FSpoutSenderEntry& Entry);

#if SPOUT_WITH_TESTS
/** Failure injection for the automation tests. Each counter makes that many next events take the failure branch. */
namespace SpoutAsyncSendTestHooks
{
	/** The next fill waits report a timeout (the fill still runs). */
	extern std::atomic<int32> TimeoutFills;
	/** The next fill observed finished is not accepted before this many milliseconds: a slow Unreal queue. */
	extern std::atomic<int32> DelayFillMs;
	/** The next drain signals are reported failed without being made. */
	extern std::atomic<int32> FailSignals;
	/** The next drain proof is not accepted before this many milliseconds: a long native copy. */
	extern std::atomic<int32> DelayDrainMs;
	/** The next installations are refused. */
	extern std::atomic<int32> FailInstalls;
	/** The next stream creation is refused, as if its worker thread could not be started. */
	extern std::atomic<int32> FailCreations;
	/** While above 0: a blocked frame's deadline in milliseconds instead of 100 (tests that must reach a flush or stop first). */
	extern std::atomic<int32> AccessDeadlineMs;

	/** Dispatches of fills to the GPU, and the fills they carried (counted since the process started). */
	extern std::atomic<int32> FillDispatches;
	extern std::atomic<int32> FillsDispatched;

	/** Flush requests holding the log's lock now (RequestOutcomeLogFlushHolding); requests that triggered the wake event. */
	extern std::atomic<int32> FlushRequestsHolding;
	extern std::atomic<int32> FlushRequestsTriggered;
	/** Called by the outcome log's shutdown (game thread) after its writer is joined, before its wake event is cleared. */
	extern TFunction<void()> OnOutcomeLogWriterJoined;
	/** Wake events the outcome log took from Unreal's pool and gave back (counted since the process started). */
	extern std::atomic<int32> OutcomeLogEventsTaken;
	extern std::atomic<int32> OutcomeLogEventsReturned;

	struct FOutcomeLogState
	{
		bool bOn = false;
		bool bWriter = false;
		bool bWake = false;
		bool bClosed = false;
	};

	/** The outcome log as the module's shutdown and startup drive it (game thread). */
	void CloseOutcomeLog();
	void ReopenOutcomeLog();
	/** A flush request as a stream's Stop makes it (any thread). */
	void RequestOutcomeLogFlush();
	/**
	 * The same request, holding the log's lock (under which it reads and triggers the wake event) HoldMs milliseconds
	 * before it triggers the event. Only this call holds; it blocks the log's other users meanwhile (rows, the writer).
	 */
	void RequestOutcomeLogFlushHolding(int32 HoldMs);
	/** Queues one row as a stream does; dropped while the log is off. */
	void PushOutcomeLogRow(const FString& Row);
	/** Game thread. */
	FOutcomeLogState GetOutcomeLogState();
}
#endif

#endif // PLATFORM_WINDOWS
