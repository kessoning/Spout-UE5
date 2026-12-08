// Copyright (c) 2026 Giovanni Muzio (Kesson)
// SPDX-License-Identifier: MIT
// Spout plugin for Unreal Engine 5 - https://github.com/kessoning/Spout-UE5

/**
 * The asynchronous receive path: Async Receive, the default. A receiver session uses it unless the Async Receive
 * input of the receive functions (FSpoutReceiver::Receive, bAsyncReceive) is off; the session's first
 * accepted call fixes the request for the session's life. No process-wide setting enables it.
 *
 * The synchronous receive (SpoutReceiver.cpp) takes Spout access and waits on the render thread
 * for the copy out of the sender's texture, and then queues Unreal's copy out of its shared slot.
 * This path moves access, copy and wait to a worker thread on the native D3D11 device. The render thread then only takes
 * the newest completed image and queues one copy of it into the same Unreal texture as the synchronous path. It
 * takes no Spout access and waits for no GPU work it queued. Its one wait: a call that finds no new
 * image while the worker's copy of one is in progress waits for that transfer to end, at most
 * InFlightWaitBoundMicroseconds (1 ms per render frame for all streams together), so that a copy completing just
 * after the call is shown now rather than lost when the next copy completes before the next call.
 *
 * A stream uses this path only while every precondition holds; otherwise, and after any failure
 * here, it uses the synchronous path and says why once.
 *
 * Parts:
 *   FSpoutNativeDevice one native D3D11 device per process, on the adapter Unreal renders with (SpoutNativeDevice.h)
 *   FSpoutAsyncStream  one receive stream at one sender identity (size, format, share handle):
 *                      three private slot textures, two shared fences, one worker thread
 * The bookkeeping (which slot may be written, which is read, what starts a transfer) is
 * SpoutSlotPool.h, which is engine-free.
 *
 * Ownership rules, all enforced here:
 *   - Spout access is taken and given back by the worker thread only, through
 *     FSpoutTextureAccessScope. The render thread never takes it for an asynchronous stream.
 *   - The worker never exits while it holds access: the stop request is seen between transfers.
 *   - Once access is taken and a copy submitted, access is given back only when that copy is proven
 *     finished (its written-fence value reached, or, after a failed signal, the event query issued
 *     after it reported done) or the worker's device was removed, as on the synchronous slot path
 *     (FSpoutSlotReceive::CopyAndWait). CompletionTimeoutMs classifies a copy as late; it never ends
 *     the wait. A late copy is never published and its transfer stays owed. A stalled GPU therefore
 *     keeps the sender's access held, and the stream's destruction (close, a new sender identity, a
 *     fallback, shutdown) waits for the worker until the copy is proven or the device is removed; a
 *     warning is logged every 5 s meanwhile.
 *   - A slot is written only when the read fence reached the value of its last read, and read
 *     only behind a queue wait on the written fence.
 *   - The stream's objects (slots, fences, the opened source, the proof query) are handed to
 *     FSpoutGpuRetirement with the fence values that prove their work finished, never released
 *     directly: the native copies it submitted and the reads Unreal queued out of its slots.
 *   - One stream object is one generation, with a number no other stream object of the process
 *     has. A new size, format or share handle destroys the stream and creates another, so an image
 *     of an old generation cannot reach the current output.
 *
 * Lock order: the stream's state lock is held for one bookkeeping call at a time and never
 * together with Spout access, with the device's context lock, or across a wait. The worker takes
 * FSpoutFrameSync::Mutex and the named access mutex as the synchronous path does, and the
 * device's context lock inside the access scope for the copy and its flush only.
 */
#pragma once

#include "CoreMinimal.h"
#include "SpoutLockRank.h"
#include "HAL/CriticalSection.h"
#include "HAL/Runnable.h"
#include "RHI.h"
#include "SpoutInstrument.h"
#include "SpoutSlotPool.h"
#include "SpoutSlotRules.h"
#include "SpoutSyncEvent.h"
#include <atomic>
#if SPOUT_WITH_INSTRUMENT
#include "HAL/Thread.h"
#endif

class FRHICommandListImmediate;
class FRHITexture;
class FRunnableThread;
class FSpoutFrameSync;
class FSpoutResourceReservation;

#if PLATFORM_WINDOWS
#include "Windows/AllowWindowsPlatformTypes.h"
#include "Windows/WindowsHWrapper.h"
#include <d3d11_4.h>
#include <d3d12.h>
#include <wrl/client.h>
#include "Windows/HideWindowsPlatformTypes.h"
#ifdef GetNextSibling
#undef GetNextSibling
#endif

/** Counters of one asynchronous stream, as FSpoutAsyncStream::GetStats copies them. */
struct FSpoutAsyncStats
{
	int64 Published = 0;
	int64 Consumed = 0;
	int64 ReplacedUnread = 0;
	int64 NoFreeSlot = 0;
	int64 AccessRefused = 0;
	int64 CopyFailed = 0;
	int64 CompletionTimeouts = 0;
	int64 PublishedAfterReuse = 0;
	int64 RuleViolations = 0;
	int64 Polls = 0;
	/** Render-thread calls that found no new image while a copy was in progress and waited for it, how many of them then took an image, and their total wait. */
	int64 InFlightWaits = 0;
	int64 InFlightWaitsDelivered = 0;
	int64 InFlightWaitMicroseconds = 0;
};

class FSpoutAsyncStream final : public FRunnable
{
public:
	/** What one sender identity is: a change of any field is a new generation and a new stream object. */
	struct FIdentity
	{
		HANDLE SharedHandle = nullptr;
		uint32 Width = 0;
		uint32 Height = 0;
		DXGI_FORMAT Format = DXGI_FORMAT_UNKNOWN;
		bool operator==(const FIdentity& O) const { return SharedHandle == O.SharedHandle && Width == O.Width && Height == O.Height && Format == O.Format; }
		bool operator!=(const FIdentity& O) const { return !(*this == O); }
	};

	/**
	 * Render thread. Builds the slots and fences for one sender identity and starts the worker.
	 * Null when a precondition fails; OutWhy then says which, and the caller uses the synchronous
	 * path. FrameSync must be open and must outlive the stream; the stream is the only user of its
	 * access and notification calls while it exists.
	 * bDecodeSrgb: each delivery decodes the slot's sRGB-encoded 10-bit values into the linear 16-bit float destination
	 * (SpoutColorDecode.h) in place of the copy; the slots are then made shader-readable.
	 */
	static TUniquePtr<FSpoutAsyncStream> Create(const FName& Name, int32 InstrumentStream, FSpoutFrameSync& FrameSync, const FIdentity& Identity, EPixelFormat PixelFormat, bool bDecodeSrgb, FString& OutWhy);

	/**
	 * Whether Async Receive can take a sender of this format: every format the receiver accepts (BGRA8, RGBA8, RGB10A2,
	 * RGBA16F, their sRGB and typeless variants). The slots have the sender's own format, so nothing is converted.
	 */
	static bool SupportsFormat(DXGI_FORMAT Format);

	/** Any thread. Stops the worker (it finishes a transfer in progress and releases access) and releases everything. */
	virtual ~FSpoutAsyncStream();

	const FIdentity& GetIdentity() const { return Identity; }
	/** Whether deliveries decode sRGB to linear (Create's bDecodeSrgb). A session that needs the other is a new stream. */
	bool DecodesSrgb() const { return bDecodeSrgb; }
	/** This stream object's generation: a number no other stream object of the process has. */
	uint64 GetGeneration() const { return Generation; }
	/**
	 * Stream objects alive in the process, any thread. Each owns its worker thread and joins it before it is gone,
	 * so 0 means no worker runs. Diagnostics and tests: a receiver that asked for the synchronous receive never
	 * adds one, and a closed one leaves none behind.
	 */
	static int32 GetLiveStreams();

	/**
	 * Render thread. Takes the newest completed image, when there is one, and queues its copy into
	 * Destination: a queue wait on the written fence, the copy, a signal of the read fence. Returns
	 * whether a copy was queued; that copy is the delivery. Never blocks on GPU work; may wait at most
	 * InFlightWaitBoundMicroseconds for a worker transfer that is in progress (WaitForCopyInFlight).
	 */
	bool ConsumeOnRenderThread(FRHICommandListImmediate& RHICmdList, FRHITexture* Destination, uint64 ReceivedBefore);

	/** The worker met an error that ends the asynchronous path for this stream: use the synchronous path. */
	bool HasFailed() const { return bFailed.load(); }
	const FString& GetFailure() const { return Failure; }

	FSpoutAsyncStats GetStats() const;

	// FRunnable
	virtual uint32 Run() override;
	virtual void Stop() override;

private:
	FSpoutAsyncStream(const FName& InName, int32 InInstrumentStream, FSpoutFrameSync& InFrameSync, const FIdentity& InIdentity, bool bInDecodeSrgb);

	bool Initialize(EPixelFormat PixelFormat, FString& OutWhy);
	/** One attempt at the owed transfer. False when it was skipped or given up; it stays owed. */
	bool TransferOnce();
	void Fail(const TCHAR* Why, HRESULT Result);
	/**
	 * Waits on the stop event for at most the poll interval. With Wait for Sender Sync and the sender's event open, it
	 * waits for the sender's signal instead, up to SyncBackstopMicroseconds.
	 */
	void WaitForNextPoll();
	/** Worker thread: follows this name's Wait for Sender Sync setting and opens the sender's event when it is wanted. */
	void RefreshSenderSync();
	/** Render thread: waits at most BoundMicroseconds (no more than InFlightWaitBoundMicroseconds) for the worker to end its transfer. Returns the time waited, in microseconds. */
	int64 WaitForCopyInFlight(int64 BoundMicroseconds);
#if SPOUT_WITH_INSTRUMENT
	/**
	 * Measurement builds only: a thread that records when the read fence advances (row kind F), that
	 * is, when a copy Unreal queued out of a slot has completed on Unreal's queue. It reads the fence
	 * and writes log rows. It takes no lock of the stream and changes none of its state.
	 */
	TUniquePtr<SpoutInstrument::FDestinationFenceWatch> ReadWatch;
#endif

	static constexpr int32 NumSlots = 3;
	/** Fixed limits of the asynchronous path, not restrictions on what senders may do. */
	static constexpr int32 PollIntervalMicroseconds = 250;
	/**
	 * The longest wait for the sender's frame sync signal. An auto-reset event wakes one waiter per signal, so a second
	 * receiver of the same sender, or a sender that stops signalling, is still polled at this interval.
	 */
	static constexpr int32 SyncBackstopMicroseconds = 2000;
	/** A wanted sync event that does not exist yet is looked for again at most this often. */
	static constexpr double SyncOpenRetrySeconds = 0.5;
	static constexpr uint32 NoSlotWaitMs = 2;
	/** A copy proven finished later than this is discarded (late); the bound never ends the wait while access is held. */
	static constexpr uint32 CompletionTimeoutMs = 100;
	static constexpr int32 MaxConsecutiveTimeouts = 8;
	/**
	 * A render-thread call that finds no new image while the worker's copy of one is in progress waits for that
	 * transfer to end, at most this long, and takes the image if it was published.
	 * At equal frame rates a copy that completes just after the call would otherwise be shown one frame later, or
	 * lost when the next copy completes before the next call. The bound is per render frame, shared by every stream and
	 * consumer: a call waits only while at least MinInFlightWaitMicroseconds of the frame's bound are left.
	 */
	static constexpr int32 InFlightWaitBoundMicroseconds = 1000;
	static constexpr int32 MinInFlightWaitMicroseconds = 100;

	const FName Name;
	const int32 InstrumentStream;
	FSpoutFrameSync& FrameSync;
	const FIdentity Identity;
	const bool bDecodeSrgb;

	/** Guards Pool, Gate, LastReadValue and Outstanding. Held for one call; never across access, a device call or a wait. */
	mutable FSpoutMutex StateMutex{ESpoutLockRank::AsyncReceiveState};
	SpoutAsync::FSlotPool Pool{NumSlots};
	SpoutAsync::FTransferGate Gate;
	uint64 LastReadValue = 0;
	/** The work the stream's objects may still be used by: native copies (worker) and reads queued by Unreal (render thread). */
	SpoutSlotRules::FOutstanding Outstanding;
	const uint64 Generation;

	// Unreal's device: the slots and both fences live there.
	Microsoft::WRL::ComPtr<ID3D12Fence> WrittenFence;
	Microsoft::WRL::ComPtr<ID3D12Fence> ReadFence;
	Microsoft::WRL::ComPtr<ID3D12Resource> SlotResources[NumSlots];
	FTextureRHIRef SlotTextures[NumSlots];

	// The worker's device: the sender's texture and the slots opened there, and the written fence.
	Microsoft::WRL::ComPtr<ID3D11Texture2D> WorkerSource;
	Microsoft::WRL::ComPtr<ID3D11Texture2D> WorkerSlots[NumSlots];
	Microsoft::WRL::ComPtr<ID3D11Fence> WorkerWrittenFence;
	/** The event query that proves a copy whose written-fence signal failed. */
	Microsoft::WRL::ComPtr<ID3D11Query> Proof;
	bool bKeyedSource = false;

	TSharedPtr<FSpoutResourceReservation, ESPMode::ThreadSafe> Reservation;

	FRunnableThread* Thread = nullptr;
	HANDLE StopEvent = nullptr;
	HANDLE PollTimer = nullptr;
	HANDLE FenceEvent = nullptr;
	/** Set by the worker each time a transfer ends (published or given up); reset by the render thread under StateMutex before it waits. */
	HANDLE TransferEndedEvent = nullptr;
	/** The render thread's own high-resolution timer for that wait (absent: the wait rounds to the system timer). */
	HANDLE ConsumeWaitTimer = nullptr;
	std::atomic<bool> bStop{false};
	std::atomic<bool> bFailed{false};
	FString Failure;

	// Worker thread only.
	uint64 WrittenValue = 0;
	int32 ConsecutiveTimeouts = 0;
	FSpoutSyncEventWaiter SyncWaiter;
	uint32 SyncSettingsSeen = MAX_uint32;
	bool bWantsSenderSync = false;
	double NextSyncOpenAttempt = 0.0;
	std::atomic<int64> SyncWakes{0};

	std::atomic<int64> Polls{0};
	std::atomic<int64> NoSlotSkips{0};
	std::atomic<int64> InFlightWaits{0};
	std::atomic<int64> InFlightWaitsDelivered{0};
	std::atomic<int64> InFlightWaitMicroseconds{0};
	/** What the worker thread cost, taken by the thread itself as it ends: CPU time in 100 ns units, and how long it ran. */
	std::atomic<int64> WorkerCpu100ns{-1};
	std::atomic<double> WorkerSeconds{0.0};
};

#if SPOUT_WITH_TESTS
/**
 * Failure injection for the automation tests, taken by the asynchronous receive's worker only (the shared-slot hooks of
 * SpoutSharedSlot.h are taken by whichever native wait comes next, which in a test with the plugin's own sender can be
 * the sender's).
 */
namespace SpoutAsyncReceiveTestHooks
{
	/** The worker's next copy is not accepted as finished before this many milliseconds; its real proof is still needed. */
	extern std::atomic<int32> DelayCompletionMs;
	/** The worker's next written-fence signals are reported failed without being made. */
	extern std::atomic<int32> FailSignals;
	/**
	 * The next receive call starts the render frame's budget for waits for a copy in progress again. An automation test
	 * runs inside one engine frame, so its earlier calls would otherwise have spent that budget.
	 */
	extern std::atomic<bool> ResetInFlightWaitBudget;
	/**
	 * While true every stream is refused when it is made, as one whose device or resources cannot be created is. Tests
	 * of the fallback to the synchronous receive use it: every sender format the receiver accepts is also served here.
	 */
	extern std::atomic<bool> RefuseStreams;
}
#endif

#endif // PLATFORM_WINDOWS
