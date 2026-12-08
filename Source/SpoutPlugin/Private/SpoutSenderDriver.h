// Copyright (c) 2026 Giovanni Muzio (Kesson)
// SPDX-License-Identifier: MIT
// Spout plugin for Unreal Engine 5 - https://github.com/kessoning/Spout-UE5

/**
 * What a placed sender does each tick, shared by the Spout Sender actor and the Spout Camera Sender component: claim its
 * name (one name, one source), hand it to Play and take it back in the level editor, pause, send through FSpoutSender,
 * and keep its Status and Publishing up to date. Game thread.
 */
#pragma once

#include "CoreMinimal.h"
#include "SpoutBPFunctionLibrary.h"
#include "UObject/WeakObjectPtr.h"

class UObject;
class UTextureRenderTarget2D;
struct FSpoutCameraData;

class FSpoutSenderDriver
{
public:
	/** What the owner asks for this tick. */
	struct FSettings
	{
		bool bEnabled = true;
		/** Keep the name published but send no new frames. */
		bool bPaused = false;
		FName SpoutName;
		ESpoutSendTextureFrom SendFrom = ESpoutSendTextureFrom::GameViewportOnly;
		/** Send From Texture Render Target 2D: the render target to send. */
		UTextureRenderTarget2D* TextureRenderTarget = nullptr;
		bool bSendInEditor = false;
		FSpoutSendOptions Options;
		/** Send From Camera: publish the rendered view as the frame data of each frame (see FSpoutCameraData). */
		bool bPublishCameraData = false;
	};

	/**
	 * Send From Camera: renders the camera's frame and returns the render target to send, or null with a Status line in
	 * the string. Called only when a frame is due. When OutCameraData is not null it receives the view that was rendered.
	 */
	using FRenderCamera = TFunctionRef<UTextureRenderTarget2D*(FString& OutProblem, FSpoutCameraData* OutCameraData)>;

	/** Owner: the actor or component, which holds the name. Status and bPublishing: its fields, written here. */
	FSpoutSenderDriver(UObject& InOwner, FString& InStatus, bool& bInPublishing);

	/** How the owner is named in Status and the log, for example "the Spout Sender actor 'Main'". */
	static FString Describe(const UObject* Holder);

	/** One tick: claims, sends or stops as Settings say. */
	void Update(const FSettings& Settings, FRenderCamera RenderCamera);

	/** Stops sending: closes the stream and releases the name it holds. Status becomes Reason. */
	void Stop(const TCHAR* Reason);

	/** True while the owner holds its name (it then needs ticking until it lets go). */
	bool IsClaimed() const { return bClaimed; }

	/** See ASpoutSenderActor::ShowPausedInEditor. */
	bool ShowPausedInEditor(const FSettings& Settings, bool bEditorInBackground);

	/** The driver of another holder of a name (an actor or a camera component), or null. */
	static FSpoutSenderDriver* Find(const UObject* Holder);

private:
	bool MaySendInEditor(const FSettings& Settings, FString& Reason) const;
	/** The level editor's sender gives its name to Play's (see Send In Editor). */
	void YieldToPlay();
	void SetProblem(const FString& NewStatus);

	UObject& Owner;
	FString& Status;
	bool& bPublishing;

	// Applied state (what is being sent now).
	bool bClaimed = false;
	FName AppliedName;
	ESpoutSendTextureFrom AppliedSendFrom = ESpoutSendTextureFrom::GameViewportOnly;
	TWeakObjectPtr<UTextureRenderTarget2D> AppliedTarget;
	int64 LastFrames = 0;
	double LastFrameAdvanceTime = 0.0;
	// The stream's frame data holds a camera record, which is cleared when Publish Camera Data is turned off.
	bool bCameraDataPublished = false;
	double NextOwnershipCheckTime = 0.0;
	FName RecentlyClosedName;
	double RecentlyClosedTime = -1000.0;
	FString LastProblem;
	// The level editor's sender gave its name to Play's and waits for Play to end.
	bool bYieldedToPlay = false;
	// Status and Publishing show the editor's pause (ShowPausedInEditor); the next tick puts back what they showed
	// before it.
	bool bShowingEditorPause = false;
	FString StatusBeforeEditorPause;
	bool bPublishingBeforeEditorPause = false;
};
