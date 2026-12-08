// Copyright (c) 2025-2026 Giovanni Muzio (Kesson)
// SPDX-License-Identifier: MIT
// Spout plugin for Unreal Engine 5 - https://github.com/kessoning/Spout-UE5

#include "SpoutSenderActor.h"

#include "Components/BillboardComponent.h"
#include "Components/SceneCaptureComponent2D.h"
#include "Engine/TextureRenderTarget2D.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "SpoutActorSupport.h"
#include "SpoutCameraCapture.h"
#include "SpoutSenderDriver.h"
#include "SpoutSettings.h"
#include "UObject/ConstructorHelpers.h"

#if WITH_EDITOR
#include "Logging/MessageLog.h"
#include "Misc/UObjectToken.h"
#endif

#define LOCTEXT_NAMESPACE "SpoutSenderActor"

ASpoutSenderActor::ASpoutSenderActor()
{
	PrimaryActorTick.bCanEverTick = true;
	PrimaryActorTick.bStartWithTickEnabled = true;
	// After the frame's game work, like the shipped example Blueprints.
	PrimaryActorTick.TickGroup = TG_PostUpdateWork;
	SceneRoot = CreateDefaultSubobject<USceneComponent>(TEXT("SceneRoot"));
	RootComponent = SceneRoot;
#if WITH_EDITORONLY_DATA
	Sprite = CreateEditorOnlyDefaultSubobject<UBillboardComponent>(TEXT("Sprite"));
	if (Sprite)
	{
		static ConstructorHelpers::FObjectFinderOptional<UTexture2D> SpriteTexture(TEXT("/Engine/EditorResources/S_Emitter"));
		Sprite->Sprite = SpriteTexture.Get();
		Sprite->SetupAttachment(SceneRoot);
		Sprite->bIsScreenSizeScaled = true;
	}
#endif
	SenderDriver = MakeShared<FSpoutSenderDriver>(*this, Status, bPublishing);
}

void ASpoutSenderActor::BeginPlay()
{
	Super::BeginPlay();
	if (GetNetMode() == NM_DedicatedServer)
	{
		Status = TEXT("Not sending: dedicated server");
		SetActorTickEnabled(false);
		return;
	}
	Status = bEnabled ? TEXT("Starting") : TEXT("Disabled");
}

void ASpoutSenderActor::EndPlay(const EEndPlayReason::Type EndPlayReason)
{
	StopSending(TEXT("Stopped"));
	Super::EndPlay(EndPlayReason);
}

void ASpoutSenderActor::Tick(float DeltaSeconds)
{
	Super::Tick(DeltaSeconds);
	UpdateSending();
}

bool ASpoutSenderActor::ShouldTickIfViewportsOnly() const
{
	// In the level editor: while Send In Editor is on, and until a stream it still holds is closed.
	return bSendInEditor || (SenderDriver && SenderDriver->IsClaimed());
}

void ASpoutSenderActor::Destroyed()
{
	// The level editor's actors get no EndPlay: deleting one must close its stream too.
	StopSending(TEXT("Stopped"));
	Super::Destroyed();
}

void ASpoutSenderActor::PostActorCreated()
{
	Super::PostActorCreated();
	// New senders only: a viewport's alpha is not an opacity, and receivers would show it as transparent. Only when Alpha
	// is still the class default: an Alpha a Blueprint subclass or a spawn template sets is kept.
	if (SendOptions.Alpha == ESpoutSendAlpha::Unchanged)
	{
		SendOptions.Alpha = ESpoutSendAlpha::Auto;
	}
#if WITH_EDITOR
	MakeNameUniqueInEditor(true);
#endif
}

void ASpoutSenderActor::SetEnabled(bool bNewEnabled)
{
	bEnabled = bNewEnabled;
	if (HasActorBegunPlay()) UpdateSending();
}

void ASpoutSenderActor::SetSpoutName(FName NewName)
{
	SpoutName = NewName;
	if (HasActorBegunPlay()) UpdateSending();
}

void ASpoutSenderActor::SetSource(ESpoutSendTextureFrom NewSendFrom, UTextureRenderTarget2D* NewTextureRenderTarget)
{
	SendFrom = NewSendFrom;
	TextureRenderTarget = NewTextureRenderTarget;
	if (HasActorBegunPlay()) UpdateSending();
}

void ASpoutSenderActor::SetPaused(bool bNewPaused)
{
	bPaused = bNewPaused;
	if (HasActorBegunPlay()) UpdateSending();
}

void ASpoutSenderActor::SetSendOptions(const FSpoutSendOptions& NewSendOptions)
{
	SendOptions = NewSendOptions;
}

void ASpoutSenderActor::SetCamera(AActor* NewCamera)
{
	Camera = NewCamera;
}

void ASpoutSenderActor::StopSending(const TCHAR* Reason)
{
	if (SenderDriver)
	{
		SenderDriver->Stop(Reason);
	}
	ReleaseCamera();
}

void ASpoutSenderActor::UpdateSending()
{
	if (!SenderDriver)
	{
		return;
	}
	if (SendFrom != ESpoutSendTextureFrom::Camera)
	{
		ReleaseCamera();
	}
	FSpoutSenderDriver::FSettings Settings;
	Settings.bEnabled = bEnabled;
	Settings.bPaused = bPaused;
	Settings.SpoutName = SpoutName;
	Settings.SendFrom = SendFrom;
	Settings.TextureRenderTarget = TextureRenderTarget;
	Settings.bSendInEditor = bSendInEditor;
	Settings.Options = SendOptions;
	Settings.bPublishCameraData = bPublishCameraData;
	SenderDriver->Update(Settings, [this](FString& OutProblem, FSpoutCameraData* OutCameraData) { return RenderCamera(OutProblem, OutCameraData); });
	if (!SenderDriver->IsClaimed())
	{
		// Not sending (stopped, refused, or yielded to Play): the camera's capture and render target are not kept.
		ReleaseCamera();
	}
}

UTextureRenderTarget2D* ASpoutSenderActor::RenderCamera(FString& OutProblem, FSpoutCameraData* OutCameraData)
{
	UCameraComponent* CameraComponent = SpoutCameraCapture::FindCamera(Camera);
	if (!CameraComponent)
	{
		OutProblem = Camera
			? FString::Printf(TEXT("Not sending: the Camera '%s' has no camera component."), *Camera->GetActorNameOrLabel())
			: FString(TEXT("Not sending: Send From is Camera but no Camera is set."));
		return nullptr;
	}
	if (!CameraCapture)
	{
		// Transient and unattached: it is placed at the camera's view for each frame and never saved.
		CameraCapture = NewObject<USceneCaptureComponent2D>(this, MakeUniqueObjectName(this, USceneCaptureComponent2D::StaticClass(), TEXT("SpoutCameraCapture")),
			RF_Transient | RF_DuplicateTransient | RF_TextExportTransient);
		SpoutCameraCapture::Configure(*CameraCapture);
		CameraCapture->RegisterComponent();
	}
	CameraCapture->ShowOnlyActors = CameraShowOnlyActors;
	CameraCapture->HiddenActors = CameraHiddenActors;
	CameraCapture->PrimitiveRenderMode = CameraShowOnlyActors.Num() > 0
		? ESceneCapturePrimitiveRenderMode::PRM_UseShowOnlyList : ESceneCapturePrimitiveRenderMode::PRM_RenderScenePrimitives;
	return SpoutCameraCapture::Render(*CameraCapture, CameraTarget, this, CameraComponent, CameraResolution, bMatchCameraAspectRatio, OutProblem, OutCameraData);
}

void ASpoutSenderActor::ReleaseCamera()
{
	if (CameraCapture)
	{
		CameraCapture->DestroyComponent();
		CameraCapture = nullptr;
	}
	CameraTarget = nullptr;
}

#if WITH_EDITOR
bool ASpoutSenderActor::ShowPausedInEditor(bool bEditorInBackground)
{
	FSpoutSenderDriver::FSettings Settings;
	Settings.bEnabled = bEnabled;
	Settings.bSendInEditor = bSendInEditor;
	return SenderDriver && SenderDriver->ShowPausedInEditor(Settings, bEditorInBackground);
}

void ASpoutSenderActor::CheckForErrors()
{
	Super::CheckForErrors();
	if (SendFrom == ESpoutSendTextureFrom::TextureRenderTarget2D && !TextureRenderTarget)
	{
		FMessageLog("MapCheck").Error()
			->AddToken(FUObjectToken::Create(this))
			->AddToken(FTextToken::Create(LOCTEXT("MissingTarget", "Send From is Texture Render Target 2D but no Texture Render Target is set: this Spout Sender will not send.")));
	}
	if (SendFrom == ESpoutSendTextureFrom::Camera && !SpoutCameraCapture::FindCamera(Camera))
	{
		FMessageLog("MapCheck").Error()
			->AddToken(FUObjectToken::Create(this))
			->AddToken(FTextToken::Create(LOCTEXT("MissingCamera", "Send From is Camera but Camera is not set to an actor with a camera: this Spout Sender will not send.")));
	}
	if (SpoutName.IsNone())
	{
		FMessageLog("MapCheck").Error()
			->AddToken(FUObjectToken::Create(this))
			->AddToken(FTextToken::Create(LOCTEXT("EmptyName", "Spout Name is empty: this Spout Sender will not send.")));
	}
	if (UWorld* World = GetWorld())
	{
		for (TActorIterator<ASpoutSenderActor> It(World); It; ++It)
		{
			if (*It != this && It->SpoutName == SpoutName && GetName() < It->GetName())
			{
				FMessageLog("MapCheck").Warning()
					->AddToken(FUObjectToken::Create(this))
					->AddToken(FTextToken::Create(FText::Format(LOCTEXT("DuplicateName", "Another Spout Sender uses the name '{0}'; only the first to start will send."), FText::FromName(SpoutName))));
			}
		}
	}
}

void ASpoutSenderActor::MakeNameUniqueInEditor(bool bNewlyPlaced)
{
	UWorld* World = GetWorld();
	if (!World || World->IsGameWorld()) return;
	// The project's default name (Project Settings > Plugins > Spout) is the base of every name made here.
	const FString Base = USpoutSettings::Get().GetDefaultSenderName();
	if (bNewlyPlaced && SpoutName == GetDefault<ASpoutSenderActor>()->SpoutName)
	{
		SpoutName = FName(*Base);
	}
	// Unique among the level's sender actors and camera sender components.
	SpoutName = SpoutActorSupport::UniqueSenderNameInEditor(this, SpoutName, Base);
}

void ASpoutSenderActor::PostEditImport()
{
	Super::PostEditImport();
	MakeNameUniqueInEditor(false);
}

void ASpoutSenderActor::PostDuplicate(bool bDuplicateForPIE)
{
	Super::PostDuplicate(bDuplicateForPIE);
	if (!bDuplicateForPIE) MakeNameUniqueInEditor(false);
}
#endif

#undef LOCTEXT_NAMESPACE
