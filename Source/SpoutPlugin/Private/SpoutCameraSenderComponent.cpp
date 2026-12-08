// Copyright (c) 2026 Giovanni Muzio (Kesson)
// SPDX-License-Identifier: MIT
// Spout plugin for Unreal Engine 5 - https://github.com/kessoning/Spout-UE5

#include "SpoutCameraSenderComponent.h"

#include "Engine/TextureRenderTarget2D.h"
#include "Engine/World.h"
#include "GameFramework/Actor.h"
#include "SpoutActorSupport.h"
#include "SpoutCameraCapture.h"
#include "SpoutSenderDriver.h"

USpoutCameraSenderComponent::USpoutCameraSenderComponent(const FObjectInitializer& ObjectInitializer)
	: Super(ObjectInitializer)
{
	PrimaryComponentTick.bCanEverTick = true;
	PrimaryComponentTick.bStartWithTickEnabled = true;
	// After the frame's game work, so the camera has moved for this frame.
	PrimaryComponentTick.TickGroup = TG_PostUpdateWork;
	bTickInEditor = true;
	SpoutCameraCapture::Configure(*this);
	// A camera's alpha is not an opacity: published opaque unless asked otherwise.
	SendOptions.Alpha = ESpoutSendAlpha::Auto;
	SenderDriver = MakeShared<FSpoutSenderDriver>(*this, Status, bPublishing);
}

void USpoutCameraSenderComponent::BeginPlay()
{
	Super::BeginPlay();
	Status = bEnabled ? TEXT("Starting") : TEXT("Disabled");
}

void USpoutCameraSenderComponent::EndPlay(const EEndPlayReason::Type EndPlayReason)
{
	if (SenderDriver)
	{
		SenderDriver->Stop(TEXT("Stopped"));
	}
	Super::EndPlay(EndPlayReason);
}

void USpoutCameraSenderComponent::OnComponentCreated()
{
	Super::OnComponentCreated();
	SpoutName = SpoutActorSupport::UniqueSenderNameInEditor(this, SpoutName, GetDefault<USpoutCameraSenderComponent>()->SpoutName.ToString());
}

void USpoutCameraSenderComponent::PostEditImport()
{
	Super::PostEditImport();
	SpoutName = SpoutActorSupport::UniqueSenderNameInEditor(this, SpoutName, GetDefault<USpoutCameraSenderComponent>()->SpoutName.ToString());
}

void USpoutCameraSenderComponent::OnComponentDestroyed(bool bDestroyingHierarchy)
{
	// A component removed in the level editor, or its actor deleted there, gets no EndPlay: its stream closes here. Not on
	// unregister: the editor unregisters and registers a component again on each property edit, and the stream goes on.
	if (SenderDriver && SenderDriver->IsClaimed())
	{
		SenderDriver->Stop(TEXT("Stopped"));
	}
	Super::OnComponentDestroyed(bDestroyingHierarchy);
}

void USpoutCameraSenderComponent::TickComponent(float DeltaTime, ELevelTick TickType, FActorComponentTickFunction* ThisTickFunction)
{
	Super::TickComponent(DeltaTime, TickType, ThisTickFunction);
	// In the level editor only while it sends or holds a stream: otherwise it costs nothing there.
	if (TickType == LEVELTICK_ViewportsOnly && !bSendInEditor && !(SenderDriver && SenderDriver->IsClaimed()))
	{
		return;
	}
	UpdateSending();
}

void USpoutCameraSenderComponent::SetEnabled(bool bNewEnabled)
{
	bEnabled = bNewEnabled;
	if (HasBegunPlay()) UpdateSending();
}

void USpoutCameraSenderComponent::SetSpoutName(FName NewName)
{
	SpoutName = NewName;
	if (HasBegunPlay()) UpdateSending();
}

void USpoutCameraSenderComponent::SetPaused(bool bNewPaused)
{
	bPaused = bNewPaused;
	if (HasBegunPlay()) UpdateSending();
}

void USpoutCameraSenderComponent::UpdateSending()
{
	if (!SenderDriver)
	{
		return;
	}
	FSpoutSenderDriver::FSettings Settings;
	Settings.bEnabled = bEnabled;
	Settings.bPaused = bPaused;
	Settings.SpoutName = SpoutName;
	Settings.SendFrom = ESpoutSendTextureFrom::Camera;
	Settings.bSendInEditor = bSendInEditor;
	Settings.Options = SendOptions;
	Settings.bPublishCameraData = bPublishCameraData;
	SenderDriver->Update(Settings, [this](FString& OutProblem, FSpoutCameraData* OutCameraData) { return RenderCamera(OutProblem, OutCameraData); });
}

UTextureRenderTarget2D* USpoutCameraSenderComponent::RenderCamera(FString& OutProblem, FSpoutCameraData* OutCameraData)
{
	UCameraComponent* CameraComponent = SpoutCameraCapture::FindCamera(Camera ? Camera.Get() : GetOwner());
	if (!CameraComponent)
	{
		OutProblem = Camera
			? FString::Printf(TEXT("Not sending: the Camera '%s' has no camera component."), *Camera->GetActorNameOrLabel())
			: FString(TEXT("Not sending: this component's actor has no camera; set Camera."));
		return nullptr;
	}
	return SpoutCameraCapture::Render(*this, CameraTarget, this, CameraComponent, Resolution, bMatchCameraAspectRatio, OutProblem, OutCameraData);
}

#if WITH_EDITOR
bool USpoutCameraSenderComponent::ShowPausedInEditor(bool bEditorInBackground)
{
	FSpoutSenderDriver::FSettings Settings;
	Settings.bEnabled = bEnabled;
	Settings.bSendInEditor = bSendInEditor;
	return SenderDriver && SenderDriver->ShowPausedInEditor(Settings, bEditorInBackground);
}
#endif
