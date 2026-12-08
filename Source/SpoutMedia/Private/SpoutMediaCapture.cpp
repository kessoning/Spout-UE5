// Copyright (c) 2026 Giovanni Muzio (Kesson)
// SPDX-License-Identifier: MIT
// Spout plugin for Unreal Engine 5 - https://github.com/kessoning/Spout-UE5

#include "SpoutMediaCapture.h"

#include "Async/Async.h"
#include "ProfilingDebugging/CpuProfilerTrace.h"
#include "RenderGraphBuilder.h"
#include "RenderGraphUtils.h"
#include "SpoutMediaBridge.h"
#include "SpoutMediaLog.h"
#include "SpoutMediaOutput.h"

#include UE_INLINE_GENERATED_CPP_BY_NAME(SpoutMediaCapture)

namespace
{
	/** The send prepared on the game thread for one captured frame. */
	class FSpoutCaptureUserData final : public FMediaCaptureUserData
	{
	public:
		explicit FSpoutCaptureUserData(TSharedPtr<SpoutMediaBridge::FSendTicket, ESPMode::ThreadSafe>&& InTicket)
			: Ticket(MoveTemp(InTicket))
		{
		}

		TSharedPtr<SpoutMediaBridge::FSendTicket, ESPMode::ThreadSafe> Ticket;
	};

	BEGIN_SHADER_PARAMETER_STRUCT(FSpoutCaptureSendParameters, )
		RDG_TEXTURE_ACCESS(Source, ERHIAccess::CopySrc)
	END_SHADER_PARAMETER_STRUCT()

	/** Whether CopyInfo covers the whole of a single-mip Source, so the send can read Source directly. */
	/**
	 * How the captured texture's values are interpreted. Phases before tone mapping capture the view's linear scene
	 * colour; tone-mapped phases hold display values whatever the target. The end-of-frame phases capture the viewport
	 * or the render target itself.
	 */
	SpoutMediaBridge::ESendSource SendSourceFor(EMediaCapturePhase Phase, bool bViewport)
	{
		switch (Phase)
		{
		case EMediaCapturePhase::BeforePostProcessing:
		case EMediaCapturePhase::AfterMotionBlur:
			return SpoutMediaBridge::ESendSource::SceneColor;
		case EMediaCapturePhase::AfterToneMap:
		case EMediaCapturePhase::AfterFXAA:
			return SpoutMediaBridge::ESendSource::Viewport;
		default:
			return bViewport ? SpoutMediaBridge::ESendSource::Viewport : SpoutMediaBridge::ESendSource::RenderTarget;
		}
	}

	bool CoversWholeTexture(const FRDGTextureDesc& Source, const FRHICopyTextureInfo& CopyInfo)
	{
		if (Source.NumMips != 1 || CopyInfo.SourceMipIndex != 0 || CopyInfo.SourcePosition != FIntVector::ZeroValue)
		{
			return false;
		}
		// A zero size means the whole texture.
		return (CopyInfo.Size.X == 0 && CopyInfo.Size.Y == 0) || (CopyInfo.Size.X == Source.Extent.X && CopyInfo.Size.Y == Source.Extent.Y);
	}
}

bool USpoutMediaCapture::InitializeCapture()
{
	if (!Cast<USpoutMediaOutput>(MediaOutput))
	{
		UE_LOG(LogSpoutMedia, Error, TEXT("Spout Media Capture: the media output is not a Spout Media Output."));
		return false;
	}
	bCapturingViewport = false;
	SetState(EMediaCaptureState::Capturing);
	return true;
}

bool USpoutMediaCapture::PostInitializeCaptureViewport(TSharedPtr<FSceneViewport>& InSceneViewport)
{
	bCapturingViewport = true;
	return true;
}

bool USpoutMediaCapture::PostInitializeCaptureRenderTarget(UTextureRenderTarget2D* InRenderTarget)
{
	bCapturingViewport = false;
	return true;
}

bool USpoutMediaCapture::UpdateSceneViewportImpl(TSharedPtr<FSceneViewport>& InSceneViewport)
{
	bCapturingViewport = true;
	return true;
}

bool USpoutMediaCapture::UpdateRenderTargetImpl(UTextureRenderTarget2D* InRenderTarget)
{
	bCapturingViewport = false;
	return true;
}

void USpoutMediaCapture::StopCaptureImpl(bool bAllowPendingFrameToBeProcess)
{
	// A capture that restarts for a new source size stops in the Preparing state and starts again at once. Its sender
	// stays open, so receivers see the size change rather than the sender disappearing; the next send resizes it.
	if (GetState() == EMediaCaptureState::Preparing)
	{
		return;
	}
	// The capture has already flushed rendering, so no frame of this sender is still in flight.
	CloseActiveSender();
}

TSharedPtr<FMediaCaptureUserData, ESPMode::ThreadSafe> USpoutMediaCapture::GetCaptureFrameUserData_GameThread()
{
	const USpoutMediaOutput* Output = Cast<USpoutMediaOutput>(MediaOutput);
	if (!Output)
	{
		return nullptr;
	}

	// Renaming the output while capturing moves the stream to the new name.
	const FName Name = Output->GetEffectiveSenderName();
	if (Name != ActiveSenderName)
	{
		CloseActiveSender();
		ActiveSenderName = Name;
	}

	TSharedPtr<SpoutMediaBridge::FSendTicket, ESPMode::ThreadSafe> Ticket = SpoutMediaBridge::PrepareSend(Name, Output->OutputOptions,
		SendSourceFor(GetDesiredCaptureOptions().CapturePhase, bCapturingViewport), nullptr);
	if (!Ticket.IsValid())
	{
		// An invalid name (logged) or no Spout: the capture's pass for this frame does nothing.
		return nullptr;
	}
	return MakeShared<FSpoutCaptureUserData, ESPMode::ThreadSafe>(MoveTemp(Ticket));
}

FIntPoint USpoutMediaCapture::GetCustomOutputSize(const FIntPoint& InSize) const
{
	// The capture allocates an output texture of this size for each frame it buffers. The send reads the captured
	// texture itself and never touches that output, so keep it as small as possible.
	return FIntPoint(16, 16);
}

EMediaCaptureResourceType USpoutMediaCapture::GetCustomOutputResourceType() const
{
	return EMediaCaptureResourceType::Texture;
}

void USpoutMediaCapture::OnCustomCapture_RenderingThread(FRDGBuilder& GraphBuilder, const FCaptureBaseData& InBaseData,
	TSharedPtr<FMediaCaptureUserData, ESPMode::ThreadSafe> InUserData, FRDGTextureRef InSourceTexture, FRDGTextureRef OutputTexture,
	const FRHICopyTextureInfo& CopyInfo, FVector2D CropU, FVector2D CropV)
{
	TRACE_CPUPROFILER_EVENT_SCOPE(Spout_MediaCaptureFrame);
	// The capture runs this pass for every frame, including those the game thread decided not to send.
	const FSpoutCaptureUserData* UserData = static_cast<const FSpoutCaptureUserData*>(InUserData.Get());
	if (!UserData || !UserData->Ticket.IsValid() || !InSourceTexture)
	{
		return;
	}

	FRDGTextureRef SendSource = InSourceTexture;
	const FRDGTextureDesc& SourceDesc = InSourceTexture->Desc;
	if (!CoversWholeTexture(SourceDesc, CopyInfo))
	{
		// A crop, or a texture with mips: send a single-mip copy of the captured region, clamped to the source. A crop
		// larger than the source can start before its corner.
		const FIntPoint Position(FMath::Clamp(CopyInfo.SourcePosition.X, 0, SourceDesc.Extent.X),
			FMath::Clamp(CopyInfo.SourcePosition.Y, 0, SourceDesc.Extent.Y));
		const FIntPoint Available = SourceDesc.Extent - Position;
		const FIntPoint Requested = (CopyInfo.Size.X > 0 && CopyInfo.Size.Y > 0) ? FIntPoint(CopyInfo.Size.X, CopyInfo.Size.Y) : Available;
		const FIntPoint RegionSize(FMath::Min(Requested.X, Available.X), FMath::Min(Requested.Y, Available.Y));
		if (RegionSize.X <= 0 || RegionSize.Y <= 0)
		{
			return;
		}

		const FRDGTextureDesc RegionDesc = FRDGTextureDesc::Create2D(RegionSize, SourceDesc.Format, FClearValueBinding::None,
			TexCreate_ShaderResource | (SourceDesc.Flags & TexCreate_SRGB));
		FRDGTextureRef Region = GraphBuilder.CreateTexture(RegionDesc, TEXT("SpoutMediaCaptureRegion"));
		FRHICopyTextureInfo RegionCopy;
		RegionCopy.SourcePosition = FIntVector(Position.X, Position.Y, 0);
		RegionCopy.SourceMipIndex = CopyInfo.SourceMipIndex;
		RegionCopy.Size = FIntVector(RegionSize.X, RegionSize.Y, 1);
		AddCopyTexturePass(GraphBuilder, InSourceTexture, Region, RegionCopy);
		SendSource = Region;
	}

	FSpoutCaptureSendParameters* Parameters = GraphBuilder.AllocParameters<FSpoutCaptureSendParameters>();
	Parameters->Source = SendSource;
	// The pass writes nothing the graph can see, so it must not be culled. The send records on the immediate command
	// list, as every other Spout send does.
	GraphBuilder.AddPass(RDG_EVENT_NAME("SpoutMediaCaptureSend"), Parameters, ERDGPassFlags::Copy | ERDGPassFlags::NeverCull,
		[Parameters, Ticket = UserData->Ticket](FRHICommandListImmediate& RHICmdList)
		{
			SpoutMediaBridge::SendOnRenderThread(RHICmdList, *Ticket, Parameters->Source->GetRHI());
		});
}

void USpoutMediaCapture::BeginDestroy()
{
	// The base class stops a running capture, which flushes rendering and closes the sender. A sender left open
	// without a running capture (a restart that failed) is closed here.
	Super::BeginDestroy();
	CloseActiveSender();
}

void USpoutMediaCapture::CloseActiveSender()
{
	const FName Name = ActiveSenderName;
	ActiveSenderName = NAME_None;
	if (Name.IsNone())
	{
		return;
	}
	if (IsInGameThread())
	{
		SpoutMediaBridge::CloseSender(Name);
	}
	else
	{
		AsyncTask(ENamedThreads::GameThread, [Name]()
		{
			SpoutMediaBridge::CloseSender(Name);
		});
	}
}
