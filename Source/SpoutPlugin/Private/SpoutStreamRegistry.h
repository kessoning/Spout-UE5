// Copyright (c) 2025-2026 Giovanni Muzio (Kesson)
// SPDX-License-Identifier: MIT
// Spout plugin for Unreal Engine 5 - https://github.com/kessoning/Spout-UE5

/**
 * Declares the stream registry and the per-stream state it hands out: FSpoutSenderEntry for a stream this process
 * publishes and FSpoutReceiverEntry for one it receives, both built on FSpoutStreamEntry.
 */
#pragma once

#include "CoreMinimal.h"
#include "SpoutLockRank.h"
#include "SpoutThreadOwner.h"
#include "SpoutBPFunctionLibrary.h"
#include "SpoutFormatPolicy.h"
#include "SpoutFrameSync.h"
#include "SpoutSenderExtras.h"
#include "SpoutAsyncReceive.h"
#include "SpoutSharedSlot.h"
#include "SpoutGpuCompletion.h"
#include "SpoutLogThrottle.h"
#include "SpoutSenderRegistration.h"
#include "SpoutLimits.h"
#include <atomic>
#include "RHI.h"
#include "UObject/WeakObjectPtr.h"
#include "UObject/ObjectKey.h"

class FSpoutAsyncSendStream;

#if PLATFORM_WINDOWS
#include "Windows/AllowWindowsPlatformTypes.h"
#include <d3d11.h>
#include <wrl/client.h>
#include "Windows/HideWindowsPlatformTypes.h"
#endif

/**
 * Forwards registration calls to the process-global Spout sender-name list.
 *
 * Each call takes the shared Spout mutex internally, so callers must already hold the owning
 * entry's ResourceMutex and must not hold the Spout mutex themselves. That ordering (entry
 * resource state, then the process-local Spout mutex) is the one the rest of the plugin uses.
 */
class FSpoutSdkSenderNameBackend final : public ISpoutSenderNameBackend
{
public:
	virtual bool CreateSender(const ANSICHAR* Utf8Name, uint32 Width, uint32 Height, void* SharedHandle, uint32 Format) override;
	virtual bool UpdateSender(const ANSICHAR* Utf8Name, uint32 Width, uint32 Height, void* SharedHandle, uint32 Format) override;
	virtual void ReleaseSenderName(const ANSICHAR* Utf8Name) override;
};

/**
 * The state every stream keeps, whichever way it goes. The registry creates the two roles, FSpoutSenderEntry and
 * FSpoutReceiverEntry, and hands each out by its own type, so code for one role cannot reach the other's fields.
 *
 * Fields are guarded in one of three ways. Some are atomic or guarded by ResourceMutex, as their comments say. State
 * that a single thread owns is grouped in a role's FRenderState or FGameState and reached through Render() or Game(),
 * which check the calling thread in builds with checks (SpoutThreadOwner.h). The rest is set at construction and
 * never changes. Construction and destruction run when no other thread holds the entry.
 */
class FSpoutStreamEntry
{
public:
	FSpoutStreamEntry(const FSpoutStreamEntry&) = delete;
	FSpoutStreamEntry& operator=(const FSpoutStreamEntry&) = delete;

	// Spout sender/receiver identifier (shared across the registry).
	FName Name;

	/**
	 * Null-terminated UTF-8 encoding of Name, produced once at construction by
	 * SpoutValidation::ValidateName. Empty when the name failed validation, which is what keeps an
	 * unusable name from ever reaching the Spout SDK. Read-only after construction.
	 */
	TArray<ANSICHAR> Utf8Name;

	/** True when Utf8Name is a usable, correctly terminated encoding. */
	bool HasValidName() const { return Utf8Name.Num() > 1; }

	/** Utf8Name as a C string, or an empty string when the name is invalid. */
	const ANSICHAR* GetUtf8Name() const { return HasValidName() ? Utf8Name.GetData() : ""; }

	uint32 Width = 0;
	uint32 Height = 0;
	// DXGI format of the shared texture. Part of the recreate identity together
	// with Width/Height: a source format change at the same resolution must recreate the shared
	// texture, otherwise CopyResource is fed mismatched formats and silently drops frames.
	DXGI_FORMAT SharedFormat = DXGI_FORMAT_UNKNOWN;
	// Whether this entry publishes or receives; fixed for its lifetime.
	const ESpoutType Type;

	/**
	 * This stream's half of the Spout access-mutex and frame-count protocol.
	 *
	 * One per entry, not one per process: the access mutex, the frame semaphore and the receiver's
	 * last-seen frame count are all per sender NAME. Opened before sender publication or
	 * receiver installation, and closed by ReleaseResources.
	 *
	 * Self-synchronising, so it is deliberately NOT guarded by ResourceMutex; see the lock order in
	 * SpoutFrameSync.h.
	 */
	FSpoutFrameSync FrameSync;

	/**
	 * Rate limiter for the "another process is holding this texture" diagnostic.
	 *
	 * Separate from the registration limiter: a contended texture is a per-frame condition on a
	 * stream that is otherwise completely healthy, and folding it into the registration limiter
	 * would let contention hide a registration failure or the other way round.
	 */
	FSpoutLogThrottle AccessLogThrottle;

	/** Measurement builds: the stream id registered with SpoutInstrument, or -1 until first used. */
	int32 InstrumentId = -1;
	/** Transfers this entry completed through the shared-slot path. Diagnostics and tests. */
	std::atomic<int64> SlotTransfers{0};

	// The shared DX11 texture: the one a sender publishes, or the receiver's opened view of the sender's. Guarded by
	// ResourceMutex.
	Microsoft::WRL::ComPtr<ID3D11Texture2D> SharedTexture;
	HANDLE SharedHandle = nullptr;

	// Protects SharedTexture/handle updates across game and render threads.
	FSpoutMutex ResourceMutex{ESpoutLockRank::Resource};
	TSharedPtr<FSpoutResourceReservation, ESPMode::ThreadSafe> NativeReservation;
	std::atomic<int64> NativeFailures{0};
	std::atomic<int64> LastNativeError{0};
	// Render-thread retry state. A new native identity resets the backoff.
	double NextNativeRetry = 0;
	double RetryDelay = 0.01;
	uint32 RetryWidth = 0, RetryHeight = 0;
	DXGI_FORMAT RetryFormat = DXGI_FORMAT_UNKNOWN;
	HANDLE RetryHandle = nullptr;
	bool CanRetry(uint32 W, uint32 H, DXGI_FORMAT Format, HANDLE Handle = nullptr)
	{
		if (RetryWidth != W || RetryHeight != H || RetryFormat != Format || RetryHandle != Handle)
		{
			RetryWidth = W; RetryHeight = H; RetryFormat = Format; RetryHandle = Handle;
			NextNativeRetry = 0; RetryDelay = 0.01;
		}
		return FPlatformTime::Seconds() >= NextNativeRetry;
	}
	void NativeFailure(HRESULT Error)
	{
		++NativeFailures; LastNativeError.store(static_cast<int64>(Error));
		NextNativeRetry = FPlatformTime::Seconds() + RetryDelay;
		RetryDelay = FMath::Min(1.0, RetryDelay * 2.0);
	}
	void NativeSuccess() { LastNativeError.store(0); NextNativeRetry = 0; RetryDelay = 0.01; }

protected:
	FSpoutStreamEntry(FName InName, ESpoutType InType);
	// Not virtual: an entry is only ever destroyed through its own role's type (MakeShared in the registry).
	~FSpoutStreamEntry() = default;
};

/** A stream this process publishes: the shared texture it writes and the Spout name it registers. */
class FSpoutSenderEntry final : public FSpoutStreamEntry
{
public:
	explicit FSpoutSenderEntry(FName InName);
	~FSpoutSenderEntry();

	/** The state the rendering thread owns. */
	struct FRenderState
	{
		/**
		 * Sender role, a send whose output options change its frames (SpoutSendConversion.h): the texture the conversion
		 * pass writes and the send then publishes, in place of the source. Created on first use, recreated on a size or
		 * format change, released with the entry. SendConvertLogged is the plan last written to the log, so a change is
		 * logged once. Render thread only.
		 */
		FTextureRHIRef SendConvertTexture;
		TSharedPtr<FSpoutResourceReservation, ESPMode::ThreadSafe> SendConvertReservation;
		FString SendConvertLogged;

		/**
		 * Sender role, render-target source, the asynchronous send (SpoutAsyncSend.h): whether this entry uses the
		 * asynchronous sender (-1 undecided, 0 synchronous, 1 asynchronous). Decided on the render thread at the first
		 * render-target send and kept for the entry's life: 0 only when its asynchronous sender could not start. An entry
		 * that a viewport sent synchronously before may move to 1, never back. Render thread only.
		 */
		int8 AsyncSendMode = -1;

		/**
		 * The shared-slot send (SpoutSharedSlot.h), when the process latched it: the slot a render-target source is copied
		 * into (the viewport's slot is held by the viewport sender). Replacing or resetting it hands its objects to
		 * FSpoutGpuRetirement with their outstanding work: they are never released directly. SlotSendRefusedFor keeps a
		 * refusal from being retried, and logged, on every frame.
		 */
		TUniquePtr<FSpoutSlotSend> SlotSend;
		FSpoutSlotSend::FIdentity SlotSendRefusedFor;
	};

	/** The rendering thread's state; the calling thread is checked in builds with checks. */
	FRenderState& Render()
	{
		SpoutThreadOwner::Check(TEXT("a sender's render state"), ESpoutThreadOwner::RenderingThread);
		return RenderState;
	}

	/**
	 * Sender role only: explicit registration state.
	 *
	 * Registration is tracked here rather than inferred from SharedTexture being non-null, because
	 * a live texture says nothing about whether Spout accepted the name. Guarded by ResourceMutex.
	 */
	FSpoutSenderRegistration Registration;

	/**
	 * The frame data buffer and frame sync event this sender publishes beside its texture (SpoutSenderExtras.h).
	 * Created on first use by the publishing thread. Self-synchronising with a leaf lock, so not under ResourceMutex.
	 */
	FSpoutSenderPublishExtras PublishExtras;

	/**
	 * Sender role, shared-slot path: a native copy into SharedTexture could not be proven finished (its signal and the
	 * event query after it both failed). The texture is then retired, never released, when it is replaced.
	 */
	bool bSharedTextureWriteUnproven = false;
	/** Synchronous sends refused because this entry belongs to its asynchronous sender (one name, one source). */
	std::atomic<int64> RefusedSynchronousSends{0};
	/**
	 * The entry's asynchronous sender while it exists. Created on the render thread; assigned and read elsewhere under
	 * ResourceMutex. Its worker is the only thread that uses SharedTexture, the registration, FrameSync's access and
	 * the announcement of this entry. Stopped (owed frames resolved, worker joined) by the destructor before
	 * ReleaseResources, outside ResourceMutex, which the worker takes to install.
	 */
	TSharedPtr<FSpoutAsyncSendStream, ESPMode::ThreadSafe> AsyncSend;

	/** Rate limiters for the per-frame send diagnostics. */
	FSpoutLogThrottle RegistrationLogThrottle;
	/** A synchronous send refused because the entry has an asynchronous sender (its own, so it never hides the installer's warnings). */
	FSpoutLogThrottle RefusedSendLogThrottle;

private:
	/** Releases the stream's resources under ResourceMutex, once its asynchronous sender has stopped. */
	void ReleaseResources();

	FRenderState RenderState;
};

/** A stream this process receives: the sender's texture opened here, and what the plugin delivers from it. */
class FSpoutReceiverEntry final : public FSpoutStreamEntry
{
public:
	explicit FSpoutReceiverEntry(FName InName);
	~FSpoutReceiverEntry();

	/** The state the rendering thread owns. */
	struct FRenderState
	{
		/**
		 * Receiver role only, Async Receive (the default): the asynchronous receive of this stream at its
		 * current sender identity, or null while the stream uses the synchronous path. Created only for a session
		 * opened with Async Receive; created, used and replaced on the render thread; destroyed there or by
		 * ReleaseResources. While it exists it is the only user of FrameSync's access and notification calls, and its
		 * worker thread is the only thread that takes Spout access for this stream. AsyncRefusedFor is the identity
		 * the asynchronous path was last refused for, so a refusal is logged once and not retried on every frame.
		 */
		TUniquePtr<FSpoutAsyncStream> Async;
		FSpoutAsyncStream::FIdentity AsyncRefusedFor;
		/**
		 * Receiver role only: whether this session, opened with Async Receive, currently steps aside for the CPU readback
		 * path because r.Spout.GPUReceiver is 0 (logged once per change). Render thread only.
		 */
		bool bAsyncDeferredToCpuPath = false;

		/**
		 * Receiver role only, a session that decodes (Color Space sRGB on a 10-bit sender), on the paths that do not decode
		 * straight from a shared slot (the CPU readback): the frame's 10-bit texels are written here in
		 * place of the received texture, and the decode pass reads them into the received texture in the same render
		 * command. Created on first use, recreated on a size or format change, released with the entry. Render thread only.
		 */
		FTextureRHIRef DecodeSource;
		TSharedPtr<FSpoutResourceReservation, ESPMode::ThreadSafe> DecodeSourceReservation;

		/**
		 * The shared-slot receive (SpoutSharedSlot.h), when the process latched it: the slots at the current sender
		 * identity. Replacing or resetting it hands its objects to FSpoutGpuRetirement with their outstanding work: they
		 * are never released directly. SlotReceiveRefusedFor keeps a refusal from being retried, and logged, on every frame.
		 */
		TUniquePtr<FSpoutSlotReceive> SlotReceive;
		FSpoutSlotReceive::FIdentity SlotReceiveRefusedFor;

		// Render-thread-owned completed image and per-destination delivery generations.
		// Weak UObject keys do not keep optional targets alive; the last resource is
		// retained only until that live target is refreshed, pruned, or the session closes.
		struct FDestinationDelivery
		{
			FTextureRHIRef Resource;
			uint64 Frame = 0;
		};
		FTextureRHIRef ReceivedFrame;
		uint64 ReceivedFrameNumber = 0;
		TMap<TWeakObjectPtr<UObject>, FDestinationDelivery> DestinationDeliveries;
	};

	/** The state the game thread owns: what the receive sessions asked for, and who uses the stream. */
	struct FGameState
	{
		/**
		 * Receiver role only: the receive mode of this session. One entry is one session per name, so the mode is
		 * the session's, decided by the first ACCEPTED receive on this entry and never changed for its life; a
		 * different mode needs Close (which removes the entry) and a new receive. Game thread only: the render
		 * commands carry the value they were queued with, which is the same for every command of one entry.
		 */
		bool bReceiveModeEstablished = false;
		bool bAsyncReceiveRequested = false;
		/** Rate limiter for refused receives that asked for the other mode. */
		FSpoutLogThrottle ReceiveModeLogThrottle;

		/**
		 * Receiver role only: the colour space of this session, the one its first accepted receive asked for. A later
		 * receive whose interpretation of the current sender format differs (SpoutFormatPolicy::ResolveReceiverInterpretation)
		 * is refused, so one session never alternates between a decoded and an undecoded texture; requests that resolve to
		 * the same interpretation (Auto and Linear on a 10-bit sender) are the same. A different colour space needs Close
		 * and a new receive. Game thread only.
		 */
		bool bColorSpaceEstablished = false;
		ESpoutColorSpace EstablishedColorSpace = ESpoutColorSpace::Auto;

		/**
		 * Receiver role only: what this session does with the alpha of each new frame, fixed by its first accepted receive
		 * like the colour space (a receive asking for another one is refused until Close). Game thread; the render command
		 * receives a copy.
		 */
		bool bAlphaEstablished = false;
		ESpoutReceiveAlpha EstablishedAlpha = ESpoutReceiveAlpha::Use;

		// Game-thread admission records; render delivery records are separately owned above.
		TMap<TWeakObjectPtr<UObject>, TSharedPtr<FSpoutResourceReservation, ESPMode::ThreadSafe>> OutputReservations;
		// Receiver role, game thread: who uses this session, for the placeable Spout Receiver actor's release rule.
		// ManagedConsumers are actors (leases). bUnmanagedConsumer records that a Blueprint or C++ caller had a receive
		// ACCEPTED on this entry; such a session is then never closed by an actor, only by Close Receiver or session
		// cleanup. Both live and die with this entry, so a Close Receiver clears them.
		TSet<FObjectKey> ManagedConsumers;
		bool bUnmanagedConsumer = false;
		// Receiver role, game thread: identity of this session, unique for the process (assigned on first query). A
		// session closed and reopened under the same name is a new entry and so has a new identity, which lets a consumer
		// tell that the per-session frame count restarted.
		uint64 ConsumerSessionId = 0;
		// Receiver role, game thread: who uses each compatible output target, so one consumer's release never drops a
		// reservation another consumer of the same target still needs.
		struct FOutputTargetUse
		{
			TSet<FObjectKey> Managed;
			bool bUnmanaged = false;
		};
		TMap<TWeakObjectPtr<UObject>, FOutputTargetUse> OutputTargetUsers;
	};

	/** The rendering thread's state; the calling thread is checked in builds with checks. */
	FRenderState& Render()
	{
		SpoutThreadOwner::Check(TEXT("a receiver's render state"), ESpoutThreadOwner::RenderingThread);
		return RenderState;
	}

	/** The game thread's state; the calling thread is checked in builds with checks. */
	FGameState& Game()
	{
		SpoutThreadOwner::Check(TEXT("a receiver's game state"), ESpoutThreadOwner::GameThread);
		return GameState;
	}

	/**
	 * Receiver role only: what the most recent render-thread receive actually used, written there and read on the
	 * game thread by GetSpoutStreamStatus. bAsyncReceiveActive is true only while this session's worker exists and
	 * has not failed. AsyncReceiveNote says why a session that asked for Async Receive runs synchronously.
	 */
	std::atomic<bool> bAsyncReceiveActive{false};
	/**
	 * Receiver role only: frames Async Receive delivered (its render-thread copy queued), for the status's
	 * FramesSubmitted. The asynchronous path does not complete transfers through FrameSync, so they are counted here;
	 * cumulative for the entry like FrameSync's own count. Render thread writes, any thread reads. Status only.
	 */
	std::atomic<int64> AsyncDeliveredFrames{0};
	void SetAsyncReceiveNote(const FString& Note) { FSpoutScopeLock Lock(&ReceiveModeNoteMutex); AsyncReceiveNote = Note; }
	FString GetAsyncReceiveNote() const { FSpoutScopeLock Lock(&ReceiveModeNoteMutex); return AsyncReceiveNote; }

	// CPU-readable staging texture for receiver readback.
	Microsoft::WRL::ComPtr<ID3D11Texture2D> StagingTexture;
	// CPU readback completion belongs to the latched receiver device, not the legacy bridge.
	FSpoutGpuCompletion CpuCompletion;
	// Receiver role: the CPU readback path's staging texture, the upload into Unreal's texture, and their overlap; held
	// while StagingTexture exists.
	TSharedPtr<FSpoutResourceReservation, ESPMode::ThreadSafe> StagingReservation;

	/** Rate limiters for the per-frame receive diagnostics. */
	FSpoutLogThrottle OutputTargetLogThrottle;
	FSpoutLogThrottle FormatLogThrottle;
	FSpoutLogThrottle OpenLogThrottle;

private:
	/** Releases the stream's resources under ResourceMutex. */
	void ReleaseResources();

	FRenderState RenderState;
	FGameState GameState;

	/** Guards AsyncReceiveNote only (render thread writes, game thread reads); never held with another lock. */
	mutable FSpoutMutex ReceiveModeNoteMutex{ESpoutLockRank::ReceiveModeNote};
	FString AsyncReceiveNote;
};

/** The process-wide streams, one entry per name and role. */
class FSpoutStreamRegistry
{
public:
	static FSpoutStreamRegistry& Get();

	// Find an existing entry, or create one. A sender and a receiver with the same name are separate entries.
	TSharedPtr<FSpoutSenderEntry> FindOrAddSender(const FName& Name);
	TSharedPtr<FSpoutSenderEntry> FindSender(const FName& Name);
	TSharedPtr<FSpoutReceiverEntry> FindOrAddReceiver(const FName& Name);
	TSharedPtr<FSpoutReceiverEntry> FindReceiver(const FName& Name);

	/** Either role's entry, for code that serves both (status queries). */
	TSharedPtr<FSpoutStreamEntry> Find(const FName& Name, ESpoutType Type);

	/**
	 * Drops one entry.
	 *
	 * The entry destructs after the registry mutex is released, so the entry's destructor takes the
	 * entry's resource mutex and the process-local Spout mutex without the registry mutex still
	 * held.
	 */
	void Remove(const FName& Name, ESpoutType Type);

	/** Drops every entry, with the same deferred-destruction property as Remove. */
	void Clear();

	/** Live entry count. Diagnostics and teardown assertions. */
	int32 Num() const;

private:
	TMap<FName, TSharedPtr<FSpoutSenderEntry>> Senders;
	TMap<FName, TSharedPtr<FSpoutReceiverEntry>> Receivers;
	// Guards both maps. Entries are destroyed after it is released.
	mutable FSpoutMutex Mutex{ESpoutLockRank::Registry};
};
