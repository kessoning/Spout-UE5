// Copyright (c) 2026 Giovanni Muzio (Kesson)
// SPDX-License-Identifier: MIT
// Spout plugin for Unreal Engine 5 - https://github.com/kessoning/Spout-UE5

#include "SpoutCameraCapture.h"

#include "Camera/CameraActor.h"
#include "Camera/CameraComponent.h"
#include "Camera/CameraTypes.h"
#include "Components/SceneCaptureComponent2D.h"
#include "Engine/TextureRenderTarget2D.h"
#include "GameFramework/Actor.h"
#include "SpoutCameraRecord.h"

namespace SpoutCameraCapture
{
	UCameraComponent* FindCamera(const AActor* Actor)
	{
		if (!Actor)
		{
			return nullptr;
		}
		if (const ACameraActor* CameraActor = Cast<ACameraActor>(Actor))
		{
			if (UCameraComponent* Camera = CameraActor->GetCameraComponent())
			{
				return Camera;
			}
		}
		return Actor->FindComponentByClass<UCameraComponent>();
	}

	void Configure(USceneCaptureComponent2D& Capture)
	{
		// Rendered only when the sender asks (CaptureScene), never by the engine on its own.
		Capture.bCaptureEveryFrame = false;
		Capture.bCaptureOnMovement = false;
		// Temporal anti-aliasing, motion blur and auto exposure keep their history between the sender's renders.
		Capture.bAlwaysPersistRenderingState = true;
		// The viewport's picture before its display encoding, which the send applies (ResolveOptions).
		Capture.CaptureSource = SCS_FinalToneCurveHDR;
	}

	FIntPoint ResolveSize(FIntPoint Resolution, bool bMatchCameraAspectRatio, float CameraAspectRatio)
	{
		const int32 Width = FMath::Clamp(Resolution.X, MinSize, MaxSize);
		int32 Height = Resolution.Y;
		if (bMatchCameraAspectRatio && CameraAspectRatio > UE_KINDA_SMALL_NUMBER)
		{
			Height = FMath::RoundToInt(Width / CameraAspectRatio);
		}
		return FIntPoint(Width, FMath::Clamp(Height, MinSize, MaxSize));
	}

	UTextureRenderTarget2D* Render(USceneCaptureComponent2D& Capture, TObjectPtr<UTextureRenderTarget2D>& Target, UObject* Outer,
		UCameraComponent* Camera, FIntPoint Resolution, bool bMatchCameraAspectRatio, FString& OutProblem,
		FSpoutCameraData* OutCameraData)
	{
		check(IsInGameThread());
		if (!Camera)
		{
			OutProblem = TEXT("Not sending: no camera to render (set Camera, or add the component to an actor with a camera).");
			return nullptr;
		}
		if (Camera->IsAttachedTo(&Capture))
		{
			// Moving the capture to the camera's view would carry the camera along, frame after frame.
			OutProblem = TEXT("Not sending: the camera is attached below the Spout Camera Sender. Attach the Spout Camera Sender to the camera, or beside it.");
			return nullptr;
		}
		FMinimalViewInfo View;
		Camera->GetCameraView(0.0f, View);

		const FIntPoint Size = ResolveSize(Resolution, bMatchCameraAspectRatio, View.AspectRatio);
		if (!Target || Target->SizeX != Size.X || Target->SizeY != Size.Y || Target->GetFormat() != PF_FloatRGBA)
		{
			UTextureRenderTarget2D* NewTarget = NewObject<UTextureRenderTarget2D>(Outer, NAME_None, RF_Transient);
			NewTarget->ClearColor = FLinearColor::Black;
			NewTarget->InitCustomFormat(Size.X, Size.Y, PF_FloatRGBA, true);
			NewTarget->UpdateResourceImmediate(true);
			Target = NewTarget;
		}

		// The camera's view, as its player camera manager would use it. The capture is moved only when it is not there
		// already, so one attached to the camera, or beside it with no offset, is not rewritten every frame.
		if (!Capture.GetComponentLocation().Equals(View.Location, 0.01) || !Capture.GetComponentRotation().Equals(View.Rotation, 0.001))
		{
			Capture.SetWorldLocationAndRotation(View.Location, View.Rotation);
		}
		Capture.ProjectionType = View.ProjectionMode;
		Capture.FOVAngle = View.FOV;
		Capture.OrthoWidth = View.OrthoWidth;
		Capture.PostProcessSettings = View.PostProcessSettings;
		Capture.PostProcessBlendWeight = View.PostProcessBlendWeight;

		UTextureRenderTarget2D* Previous = Capture.TextureTarget;
		Capture.TextureTarget = Target;
		Capture.CaptureScene();
		Capture.TextureTarget = Previous;
		if (OutCameraData)
		{
			*OutCameraData = SpoutCameraRecord::Make(View, Size, Capture.GetWorld());
		}
		return Target;
	}

	FSpoutSendOptions ResolveOptions(const FSpoutSendOptions& Options)
	{
		FSpoutSendOptions Resolved = Options;
		if (Resolved.Alpha == ESpoutSendAlpha::Auto)
		{
			Resolved.Alpha = ESpoutSendAlpha::Opaque;
		}
		if (Resolved.PublishAs == ESpoutSendFormat::SameAsSource)
		{
			Resolved.PublishAs = ESpoutSendFormat::Bgra8;
		}
		return Resolved;
	}
}
