// Copyright (c) 2025-2026 Giovanni Muzio (Kesson)
// SPDX-License-Identifier: MIT
// Spout plugin for Unreal Engine 5 - https://github.com/kessoning/Spout-UE5

/**
 * Reproducible performance baselines for the plugin's send and receive paths.
 *
 * Each scenario runs inside one packaged host process, warms up, then measures for a fixed
 * duration and writes a JSON result next to the smoke markers. Nothing is sampled from a profiler
 * the harness cannot read back deterministically: the per-frame numbers come from the engine's own
 * game/render/GPU timers, and the aggregates (mean, p95, p99, peak) are computed here so the same
 * run produces the same file on every engine in the matrix.
 *
 * The scenarios that need a peer produce their own. A second in-process sender feeds every
 * receiver scenario, which covers the "sender and receiver in one Unreal process" case and is
 * what makes these baselines runnable unattended instead of pending on an external application.
 */
#pragma once

#include "CoreMinimal.h"
#include "Containers/Ticker.h"
#include "UObject/StrongObjectPtr.h"
#include "SpoutHostTestViewportProbe.h"

class UMaterialInstanceDynamic;
class UTexture2D;
class UTextureRenderTarget2D;

namespace SpoutHostTest
{
	enum class EPerfScenario : uint8
	{
		None,
		Baseline,
		Sender1080p,
		Receiver1080p,
		Sender4K,
		Receiver4K,
		MultiStream,
		CpuFallback,
		IdleReceiver,
		ResizeChurn,
		StartupShutdown,
		RestartPaced,
		MultiStream8,      // 8 streams, sender and receiver each
		Receiver1080p10,   // 1080p RGB10A2 source
		Receiver4K10,      // 4K RGB10A2 source
		Consumers8,        // one 1080p stream read by 8 consumers, each with its own material instance
		Consumers32,       // one 1080p stream read by 32 consumers
		Unconsumed,        // receiver opened during warm-up, then not called while the sender keeps publishing
		ViewportWindow,    // the whole-window viewport sender at 1920x1080 under a fixed GPU load
		ViewportRelease    // process GPU memory before viewport senders open, while they send, and after they close
	};

	class FPerfHarness
	{
	public:
		/** True when -SpoutPerf=<scenario> names a scenario this build knows. */
		static bool IsRequested();

		/** The requested scenario, or None. Also used to report an unknown name as a failure. */
		static EPerfScenario GetRequestedScenario();

		static void Start();
		static void Stop();

		static bool HasPassed();
		static bool WasStarted();

	private:
		struct FFrameSample
		{
			double TotalMs = 0.0;
			double GameThreadMs = 0.0;
			double RenderThreadMs = 0.0;
			double GpuMs = -1.0;
		};

		bool Tick(float DeltaSeconds);

		/** Builds the render targets and opens whatever streams the scenario needs. */
		bool SetUpScenario();

		/** One frame of the scenario's own work: publish, receive, resize, churn. */
		void DriveScenario(int32 FrameIndex);

		void RecordSample(float DeltaSeconds);
		void ObserveDelivery();
		bool IsObservedFrame(int32 InFrameIndex) const { return ObserveEvery <= 1 || InFrameIndex % ObserveEvery == 0; }
		void WriteResults();
		void FailAndFinish(const FString& Reason);

		/** Creates a render target of the scenario's resolution, or null on rejection. */
		UTextureRenderTarget2D* MakeRenderTarget(int32 Width, int32 Height) const;

		static FPerfHarness* Instance;

		FTSTicker::FDelegateHandle TickerHandle;

		EPerfScenario Scenario = EPerfScenario::None;
		FString ScenarioName;

		int32 Width = 1920;
		int32 Height = 1080;
		int32 StreamCount = 1;
		bool bUsesSender = false;
		bool bUsesReceiver = false;
		bool bGpuReceiverPath = true;
		/** Source render-target format. RGB10A2 sources store each byte of the pixel sequence as its nearest 10-bit value. */
		EPixelFormat SourceFormat = PF_B8G8R8A8;
		/** Receive calls per stream and frame; consumers beyond the first use their own material instance. */
		int32 ConsumerCount = 1;
		/** The receiver is not called during the measured window; delivery is observed at the sender instead. */
		bool bUnconsumed = false;
		int32 ConsumerAcceptedReceives = 0;
		int32 ConsumerRejectedReceives = 0;
		/**
		 * The pixel observer drains the render queue and reads one pixel back per stream, which costs far more render
		 * time than the streams themselves. With -SpoutPerfObserveEvery=N it runs on every Nth work frame only, and
		 * the delivery gate counts the opportunities of those frames, so the mean frame timings approach the cost of
		 * the streams alone while every observed frame is still checked. N is at most 15, so at least one frame in 15
		 * still carries the observer and the 95th and 99th percentiles keep including it. 1 (the default) observes
		 * every frame; some scenarios always do (see Start).
		 */
		int32 ObserveEvery = 1;

		double WarmupSeconds = 5.0;
		double MeasureSeconds = 60.0;
		double StartTimeSeconds = 0.0;
		double MeasureStartTimeSeconds = 0.0;
		bool bMeasuring = false;
		bool bFinished = false;
		bool bPassed = false;
		FString FailureReason;

		int32 FrameIndex = 0;
		int32 MeasuredFrames = 0;

		/** Every receiver scenario must genuinely receive at least once, or the run is not a baseline. */
		int32 AcceptedReceives = 0;
		int32 RejectedReceives = 0;
		int32 AcceptedSends = 0;
		int32 RejectedSends = 0;
		int32 ResizeEvents = 0;
		int32 StreamRestartEvents = 0;
		double NextWorkSeconds = 0.0;
		double LastWorkSeconds = 0.0;
		int32 ExpectedDeliveries = 0;
		int32 ObservedDeliveries = 0;
		int32 PixelMismatches = 0;
		int32 StaleObservations = 0;
		double ValidationSeconds = 0.0;
		double PeakCloseReceiverMs = 0, PeakCloseSenderMs = 0, PeakSendCallMs = 0, PeakReceiveCallMs = 0, PeakObserverMs = 0;
		double CloseReceiverSeconds = 0, CloseSenderSeconds = 0;

		TArray<int32> PublishedSequences;
		TArray<int32> ObservedSequences;
		TArray<int64> PreviousReceiverSubmissions;
		TArray<double> LastProgressTimes;
		TMap<int32, double> PublishTimes;
		TArray<double> DeliveryLatenciesMs;
		TArray<TUniquePtr<FViewportSenderProbe>> PixelProbes;

		TArray<FFrameSample> Samples;

		double CpuPercentAccumulator = 0.0;
		int32 CpuPercentSamples = 0;
		uint64 PeakWorkingSetBytes = 0;

		/** Viewport scenarios: the senders send the game viewport (the whole window, or Game Viewport Only), not a render target. */
		bool bViewportSend = false;
		/** The release scenario: nothing is sent during warm-up; the senders close when the measured window ends. */
		bool bViewportRelease = false;
		/** Full copies of a 3840x2160 RGBA16F texture queued on the GPU each frame (-SpoutPerfGpuLoadCopies=). */
		int32 GpuLoadCopies = 0;
		TStrongObjectPtr<UTextureRenderTarget2D> GpuLoadSource;
		TStrongObjectPtr<UTextureRenderTarget2D> GpuLoadTarget;
		/** Each viewport sender's frame count (Spout's frame-count semaphore, read by the probe); -1 before it is advertised. */
		TArray<int64> LastSenderFrames;
		uint32 ViewportStreamWidth = 0, ViewportStreamHeight = 0, ViewportStreamDxgiFormat = 0;
		bool bViewportSendersClosed = false;
		double ViewportSendersClosedSeconds = 0.0;
		double MaxNoProgressWhileSending = 0.0;
		/** Process dedicated GPU memory (DXGI, Unreal's adapter) and working set, sampled in each phase of the release scenario. */
		TArray<int64> LocalMemoryBefore, LocalMemoryWhileSending, LocalMemoryAfter;
		TArray<int64> WorkingSetBefore, WorkingSetWhileSending, WorkingSetAfter;

		TArray<TStrongObjectPtr<UTextureRenderTarget2D>> SourceRenderTargets;
		TArray<TStrongObjectPtr<UTexture2D>> ReceivedTextures;
		TArray<TStrongObjectPtr<UMaterialInstanceDynamic>> ReceivedMaterials;
		TArray<TStrongObjectPtr<UTexture2D>> ConsumerTextures;
		TArray<TStrongObjectPtr<UMaterialInstanceDynamic>> ConsumerMaterials;
		TArray<FName> SenderNames;
	};
}
