// Copyright (c) 2025-2026 Giovanni Muzio (Kesson)
// SPDX-License-Identifier: MIT
// Spout plugin for Unreal Engine 5 - https://github.com/kessoning/Spout-UE5

#include "SpoutSenderDriver.h"

#include "Components/ActorComponent.h"
#include "Engine/TextureRenderTarget2D.h"
#include "Engine/World.h"
#include "GameFramework/Actor.h"
#include "SpoutActorSupport.h"
#include "SpoutCameraCapture.h"
#include "SpoutCameraRecord.h"
#include "SpoutCameraSenderComponent.h"
#include "SpoutModule.h"
#include "SpoutSender.h"
#include "SpoutSenderExtras.h"
#include "SpoutSenderActor.h"
#include "SpoutSettings.h"

namespace
{
	// How long a name this sender just closed may still be listed by Spout (unregistration completes on the render
	// thread), during which it is not mistaken for another application's sender.
	constexpr double RecentlyClosedGraceSeconds = 2.0;
	// How often a refused ownership check is retried.
	constexpr double OwnershipRetrySeconds = 1.0;
	// How long an accepted request may go without a published frame before Status says so.
	constexpr double NoFrameNoticeSeconds = 2.0;
}

FSpoutSenderDriver::FSpoutSenderDriver(UObject& InOwner, FString& InStatus, bool& bInPublishing)
	: Owner(InOwner)
	, Status(InStatus)
	, bPublishing(bInPublishing)
{
}

FString FSpoutSenderDriver::Describe(const UObject* Holder)
{
	if (const AActor* Actor = Cast<AActor>(Holder))
	{
		return FString::Printf(TEXT("the Spout Sender actor '%s'"), *Actor->GetActorNameOrLabel());
	}
	if (const UActorComponent* Component = Cast<UActorComponent>(Holder))
	{
		const AActor* ComponentOwner = Component->GetOwner();
		return FString::Printf(TEXT("the Spout Camera Sender component '%s' of '%s'"), *Component->GetName(),
			ComponentOwner ? *ComponentOwner->GetActorNameOrLabel() : TEXT("?"));
	}
	return FString(TEXT("?"));
}

FSpoutSenderDriver* FSpoutSenderDriver::Find(const UObject* Holder)
{
	if (const ASpoutSenderActor* Actor = Cast<ASpoutSenderActor>(Holder))
	{
		return Actor->SenderDriver.Get();
	}
	if (const USpoutCameraSenderComponent* Component = Cast<USpoutCameraSenderComponent>(Holder))
	{
		return Component->SenderDriver.Get();
	}
	return nullptr;
}

bool FSpoutSenderDriver::MaySendInEditor(const FSettings& Settings, FString& Reason) const
{
	if (!Settings.bSendInEditor)
	{
		Reason = TEXT("Not sending in the editor: Send In Editor is off");
		return false;
	}
	if (USpoutSettings::Get().StartupPolicy != ESpoutStartupPolicy::EditorAndPlay)
	{
		Reason = TEXT("Not sending in the editor: Project Settings > Plugins > Spout > Startup Policy is Play only");
		return false;
	}
	return true;
}

void FSpoutSenderDriver::YieldToPlay()
{
	Stop(TEXT("Paused while Play runs: Play's copy of this sender sends the name"));
	bYieldedToPlay = true;
}

void FSpoutSenderDriver::SetProblem(const FString& NewStatus)
{
	bPublishing = false;
	Status = NewStatus;
	// Actionable problems are logged once when they appear, never per frame.
	if (LastProblem != NewStatus)
	{
		LastProblem = NewStatus;
		const FString Who = Describe(&Owner);
		// "the Spout Sender actor 'X'" reads as "Spout Sender actor 'X'" at the start of a line.
		UE_LOG(LogSpoutPlugin, Warning, TEXT("%s: %s"), *Who.RightChop(4), *NewStatus);
	}
}

void FSpoutSenderDriver::Stop(const TCHAR* Reason)
{
	if (bClaimed)
	{
		// Only a name this sender claimed and checked is ever closed by it.
		USpoutBPFunctionLibrary::CloseSender(AppliedName);
		SpoutActorSupport::ReleaseSenderName(AppliedName, &Owner);
		RecentlyClosedName = AppliedName;
		RecentlyClosedTime = FPlatformTime::Seconds();
		bClaimed = false;
	}
	bPublishing = false;
	AppliedName = NAME_None;
	AppliedTarget.Reset();
	LastFrames = 0;
	bCameraDataPublished = false;
	Status = Reason;
}

void FSpoutSenderDriver::Update(const FSettings& Settings, FRenderCamera RenderCamera)
{
	if (bShowingEditorPause)
	{
		bShowingEditorPause = false;
		Status = StatusBeforeEditorPause;
		bPublishing = bPublishingBeforeEditorPause;
	}
	UWorld* World = Owner.GetWorld();
	const bool bInEditor = SpoutActorSupport::IsInLevelEditorWorld(&Owner);
	if (!World || (!World->IsGameWorld() && !bInEditor) || World->GetNetMode() == NM_DedicatedServer)
	{
		return;
	}
	if (!Settings.bEnabled)
	{
		if (bClaimed || Status != TEXT("Disabled")) Stop(TEXT("Disabled"));
		LastProblem.Reset();
		return;
	}
	const double Now = FPlatformTime::Seconds();
	if (bInEditor)
	{
		FString Reason;
		if (!MaySendInEditor(Settings, Reason))
		{
			if (bClaimed || Status != Reason) Stop(*Reason);
			bYieldedToPlay = false;
			return;
		}
		if (bYieldedToPlay)
		{
			if (SpoutActorSupport::IsPlaySessionRunning())
			{
				return;
			}
			// Play has ended and closed the name. It may still be listed for a moment, while its unregistration
			// completes on the render thread: treated as just closed by this sender, not as another sender.
			bYieldedToPlay = false;
			RecentlyClosedName = Settings.SpoutName;
			RecentlyClosedTime = Now;
			NextOwnershipCheckTime = 0.0;
		}
	}
	const bool bCamera = Settings.SendFrom == ESpoutSendTextureFrom::Camera;
	UTextureRenderTarget2D* Target = Settings.SendFrom == ESpoutSendTextureFrom::TextureRenderTarget2D ? Settings.TextureRenderTarget : nullptr;

	// A different name releases the old one first; a different source under the same name restarts the stream so two
	// sources never feed one name.
	if (bClaimed && AppliedName != Settings.SpoutName)
	{
		Stop(TEXT("Renaming"));
	}
	else if (bClaimed && (AppliedSendFrom != Settings.SendFrom || AppliedTarget.Get() != Target))
	{
		USpoutBPFunctionLibrary::CloseSender(AppliedName);
		AppliedSendFrom = Settings.SendFrom;
		AppliedTarget = Target;
		LastFrames = 0;
		LastFrameAdvanceTime = Now;
	}

	if (Settings.SendFrom == ESpoutSendTextureFrom::TextureRenderTarget2D && !Target)
	{
		if (bClaimed) Stop(TEXT("Stopped"));
		SetProblem(TEXT("Not sending: Send From is Texture Render Target 2D but no Texture Render Target is set."));
		return;
	}
	if (Settings.SpoutName.IsNone() || Settings.SpoutName.ToString().TrimStartAndEnd().IsEmpty())
	{
		SetProblem(TEXT("Not sending: Spout Name is empty."));
		return;
	}

	if (!bClaimed)
	{
		if (Now < NextOwnershipCheckTime) return;
		NextOwnershipCheckTime = Now + OwnershipRetrySeconds;
		const UObject* Holder = nullptr;
		bool bTakenFromEditor = false;
		if (!SpoutActorSupport::ClaimSenderName(Settings.SpoutName, &Owner, Holder))
		{
			// While Play runs, Play's sender takes a name the level editor's sender holds; that one resumes after Play.
			FSpoutSenderDriver* EditorHolder = SpoutActorSupport::IsInLevelEditorWorld(Holder) ? Find(Holder) : nullptr;
			if (!bInEditor && EditorHolder)
			{
				EditorHolder->YieldToPlay();
				bTakenFromEditor = SpoutActorSupport::ClaimSenderName(Settings.SpoutName, &Owner, Holder);
			}
			else if (bInEditor && Holder && !SpoutActorSupport::IsInLevelEditorWorld(Holder))
			{
				// The other way round: Play already sends this name; this one waits for Play to end.
				YieldToPlay();
				return;
			}
			if (!bTakenFromEditor)
			{
				SetProblem(FString::Printf(TEXT("Not sending: the name '%s' is already used by %s."), *Settings.SpoutName.ToString(),
					Holder ? *Describe(Holder) : TEXT("another sender")));
				return;
			}
		}
		// A name just closed by this sender, or by the level editor's sender that handed it over, may still be listed
		// while its unregistration completes: it is not another sender.
		// The same holds for a name another sender of this game released a moment ago: a component a Blueprint's
		// construction script just remade, for example, whose predecessor closed the name.
		const bool bJustClosedByUs = bTakenFromEditor || (Settings.SpoutName == RecentlyClosedName && Now - RecentlyClosedTime < RecentlyClosedGraceSeconds)
			|| SpoutActorSupport::WasSenderNameReleasedWithin(Settings.SpoutName, RecentlyClosedGraceSeconds);
		if (!bJustClosedByUs)
		{
			if (SpoutActorSupport::IsPublishedByThisProcess(Settings.SpoutName))
			{
				SpoutActorSupport::ReleaseSenderName(Settings.SpoutName, &Owner);
				SetProblem(FString::Printf(TEXT("Not sending: the name '%s' is already published in this game by a Blueprint or C++ sender."), *Settings.SpoutName.ToString()));
				return;
			}
			if (SpoutActorSupport::IsAdvertised(Settings.SpoutName))
			{
				SpoutActorSupport::ReleaseSenderName(Settings.SpoutName, &Owner);
				SetProblem(FString::Printf(TEXT("Not sending: another application already publishes a Spout sender named '%s'."), *Settings.SpoutName.ToString()));
				return;
			}
		}
		bClaimed = true;
		AppliedName = Settings.SpoutName;
		AppliedSendFrom = Settings.SendFrom;
		AppliedTarget = Target;
		LastFrames = 0;
		LastFrameAdvanceTime = Now;
		LastProblem.Reset();
	}

	if (Settings.bPaused)
	{
		// The name stays claimed and, once a frame was sent, published: receivers keep showing its last frame.
		bPublishing = false;
		LastFrameAdvanceTime = Now;
		LastProblem.Reset();
		Status = FString::Printf(TEXT("Paused: '%s' stays published, and receivers keep its last frame"), *AppliedName.ToString());
		return;
	}

	FSpoutSendOptions Options = Settings.Options;
	ESpoutSendTextureFrom SendFrom = AppliedSendFrom;
	if (bCamera)
	{
		Options = SpoutCameraCapture::ResolveOptions(Options);
		// The scene is rendered only for a frame the frame-rate cap lets through.
		if (!FSpoutSender::IsFrameDue(AppliedName, Options.MaxFrameRate))
		{
			return;
		}
		FString Problem;
		FSpoutCameraData CameraData;
		Target = RenderCamera(Problem, Settings.bPublishCameraData ? &CameraData : nullptr);
		if (!Target)
		{
			SetProblem(Problem);
			return;
		}
		SendFrom = ESpoutSendTextureFrom::TextureRenderTarget2D;
		// Frame data set before Send travels with the frame Send queues, so the record describes this very frame.
		if (Settings.bPublishCameraData)
		{
			SpoutSenderExtras::SetFrameData(AppliedName, SpoutCameraRecord::ToJson(CameraData), SpoutFrameData::DefaultCapacityBytes);
			bCameraDataPublished = true;
		}
	}
	if (bCameraDataPublished && !(bCamera && Settings.bPublishCameraData))
	{
		// Receivers would otherwise keep reading the last camera record as if it described the frames that follow.
		SpoutSenderExtras::SetFrameData(AppliedName, FString(), SpoutFrameData::DefaultCapacityBytes);
		bCameraDataPublished = false;
	}

	// In the level editor the viewport sources send the level editor's viewport or window. The stream belongs to this
	// sender's world: the end of Play closes Play's senders and leaves the level editor's running.
	const bool bAccepted = FSpoutSender::Send(AppliedName, SendFrom, Target,
		bInEditor ? ESpoutViewportTarget::LevelEditor : ESpoutViewportTarget::Game, &Owner, &Options);
	if (!bAccepted)
	{
		bPublishing = false;
		if (bCamera)
		{
			SetProblem(TEXT("Not sending: the camera's frame was refused (its size; see the Output Log)."));
		}
		else if (SendFrom == ESpoutSendTextureFrom::TextureRenderTarget2D)
		{
			SetProblem(TEXT("Not sending: the Texture Render Target was refused (size, format or mips; see the Output Log)."));
		}
		else
		{
			// Ordinary and quiet: for example the first frames of Play, before the game viewport exists.
			Status = bInEditor ? TEXT("Waiting for a level viewport") : TEXT("Waiting for the game viewport");
		}
		return;
	}
	// A capped stream publishes less often: it is quiet for longer before Status says no frame is published.
	const double NoticeSeconds = Options.MaxFrameRate > 0.0f ? FMath::Max(NoFrameNoticeSeconds, 2.0 / Options.MaxFrameRate) : NoFrameNoticeSeconds;
	const int64 Frames = USpoutBPFunctionLibrary::GetSpoutStreamStatus(AppliedName, ESpoutType::Sender).FramesSubmitted;
	if (Frames < LastFrames)
	{
		// The stream was published again under this name (a Game Viewport (Whole Window) name whose options started or
		// stopped converting), so its count started over.
		LastFrames = 0;
	}
	if (Frames > LastFrames)
	{
		LastFrames = Frames;
		LastFrameAdvanceTime = Now;
		bPublishing = true;
		LastProblem.Reset();
		Status = FString::Printf(TEXT("Sending '%s'"), *AppliedName.ToString());
		bool bRealtime = true;
		if (bInEditor && !bCamera && SendFrom != ESpoutSendTextureFrom::TextureRenderTarget2D && FSpoutModule::GetLevelViewport(bRealtime).IsValid() && !bRealtime)
		{
			Status += TEXT(" (the level viewport is not Realtime: the image changes only when the viewport redraws)");
		}
	}
	else if (Now - LastFrameAdvanceTime > NoticeSeconds)
	{
		bPublishing = false;
		Status = FString::Printf(TEXT("Requested, but no frame published for %.0f s (see the Output Log)"), Now - LastFrameAdvanceTime);
	}
	else if (!bPublishing)
	{
		Status = TEXT("Request accepted; waiting for the first published frame");
	}
}

bool FSpoutSenderDriver::ShowPausedInEditor(const FSettings& Settings, bool bEditorInBackground)
{
	FString Reason;
	if (!SpoutActorSupport::IsInLevelEditorWorld(&Owner) || (!bClaimed && !(Settings.bEnabled && MaySendInEditor(Settings, Reason))))
	{
		return false;
	}
	if (!bShowingEditorPause)
	{
		bShowingEditorPause = true;
		StatusBeforeEditorPause = Status;
		bPublishingBeforeEditorPause = bPublishing;
	}
	Status = SpoutActorSupport::PausedInEditorStatus(bEditorInBackground);
	bPublishing = false;
	return true;
}
