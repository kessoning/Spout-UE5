// Copyright (c) 2026 Giovanni Muzio (Kesson)
// SPDX-License-Identifier: MIT
// Spout plugin for Unreal Engine 5 - https://github.com/kessoning/Spout-UE5

// The receive half of SpoutMediaBridge.h. The send half lives in SpoutSender.cpp, beside the send path it shares.

#include "SpoutMediaBridge.h"

#include "SpoutEngineCompat.h"
#include "SpoutLimits.h"
#include "SpoutLogThrottle.h"
#include "SpoutModule.h"
#include "SpoutReceiver.h"
#include "SpoutValidation.h"

#include "Engine/Texture2D.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "RHICommandList.h"

namespace
{
	FSpoutLogThrottle GFramePoolLogThrottle(5.0);

	bool IsSupportedFormat(EPixelFormat Format)
	{
		return Format == PF_R8G8B8A8 || Format == PF_B8G8R8A8 || Format == PF_A2B10G10R10 || Format == PF_FloatRGBA;
	}
}

bool SpoutMediaBridge::Receive(FName Name, ESpoutColorSpace ColorSpace, ESpoutReceiveAlpha Alpha, bool bAsyncReceive, const UObject* Consumer,
	UTexture2D*& OutTexture, ESpoutReceiveResult& OutResult)
{
	check(IsInGameThread());
	// No material: the receiver only keeps its texture, which the Media Player copies on the render thread.
	UMaterialInstanceDynamic* Material = nullptr;
	OutTexture = nullptr;
	OutResult = ESpoutReceiveResult::Accepted;
	return FSpoutReceiver::Receive(Name, nullptr, NAME_None, Material, OutTexture, nullptr, ColorSpace, bAsyncReceive, Consumer, &OutResult, Alpha);
}

void SpoutMediaBridge::ReleaseReceiver(FName Name, const UObject* Consumer)
{
	check(IsInGameThread());
	FSpoutReceiver::ReleaseManagedConsumer(Name, Consumer, nullptr, NAME_None, nullptr);
}

FString SpoutMediaBridge::DescribeResult(ESpoutReceiveResult Result)
{
	return FSpoutReceiver::DescribeResult(Result);
}

bool SpoutMediaBridge::IsValidSenderName(FName Name, FString* OutReason)
{
	const SpoutValidation::EResult Result = SpoutValidation::ValidateName(Name);
	if (Result != SpoutValidation::EResult::Ok && OutReason)
	{
		*OutReason = SpoutValidation::ToString(Result);
	}
	return Result == SpoutValidation::EResult::Ok;
}

SpoutMediaBridge::FCopiedFrame SpoutMediaBridge::CopyFrame_RenderThread(FRHICommandListImmediate& RHICmdList, FRHITexture* Source, FFramePool& Pool)
{
	check(IsInRenderingThread());
	TRACE_CPUPROFILER_EVENT_SCOPE(Spout_MediaCopyFrame);
	if (!Source)
	{
		return FCopiedFrame();
	}
	const FRHITextureDesc& SourceDesc = Source->GetDesc();
	if (SourceDesc.Dimension != ETextureDimension::Texture2D || SourceDesc.NumMips != 1 || SourceDesc.NumSamples != 1
		|| SourceDesc.ArraySize != 1 || !IsSupportedFormat(SourceDesc.Format))
	{
		return FCopiedFrame();
	}
	const bool bSRGB = EnumHasAnyFlags(SourceDesc.Flags, ETextureCreateFlags::SRGB);

	const int32 Index = Pool.Next;
	FTextureRHIRef& Destination = Pool.Textures[Index];
	if (!Destination.IsValid() || Destination->GetDesc().Extent != SourceDesc.Extent || Destination->GetDesc().Format != SourceDesc.Format
		|| EnumHasAnyFlags(Destination->GetDesc().Flags, ETextureCreateFlags::SRGB) != bSRGB)
	{
		// Released with its last use already recorded: the RHI keeps a texture alive until the GPU is done with it.
		Destination.SafeRelease();
		Pool.Reservations[Index].Reset();
		int64 Bytes = 0;
		if (!SpoutLimits::FrameBytes(SourceDesc.Extent.X, SourceDesc.Extent.Y, SourceDesc.Format, Bytes))
		{
			return FCopiedFrame();
		}
		TSharedPtr<FSpoutResourceReservation, ESPMode::ThreadSafe> Reservation = FSpoutResourceReservation::TryReserve(Bytes);
		if (!Reservation)
		{
			if (GFramePoolLogThrottle.ShouldLog())
			{
				UE_LOG(LogSpoutPlugin, Warning, TEXT("Spout Media Source: the retained-memory budget (r.Spout.MaxRetainedMiB) has no room for a %dx%d frame; the player keeps its last frame until it has."),
					SourceDesc.Extent.X, SourceDesc.Extent.Y);
			}
			return FCopiedFrame();
		}
		ETextureCreateFlags Flags = ETextureCreateFlags::ShaderResource;
		if (bSRGB)
		{
			Flags |= ETextureCreateFlags::SRGB;
		}
		const FRHITextureCreateDesc Desc = FRHITextureCreateDesc::Create2D(TEXT("SpoutMediaFrame"), SourceDesc.Extent.X, SourceDesc.Extent.Y, SourceDesc.Format)
			.SetFlags(Flags)
			.SetInitialState(ERHIAccess::SRVMask);
		Destination = SpoutEngineCompat::CreateTexture(RHICmdList, Desc);
		if (!Destination.IsValid())
		{
			if (GFramePoolLogThrottle.ShouldLog())
			{
				UE_LOG(LogSpoutPlugin, Warning, TEXT("Spout Media Source: could not create a %dx%d frame texture."), SourceDesc.Extent.X, SourceDesc.Extent.Y);
			}
			return FCopiedFrame();
		}
		Pool.Reservations[Index] = MoveTemp(Reservation);
	}

	// The receiver's texture is sampled by materials and written by the receive path, so its state is not known here.
	RHICmdList.Transition({
		FRHITransitionInfo(Destination, ERHIAccess::Unknown, ERHIAccess::CopyDest),
		FRHITransitionInfo(Source, ERHIAccess::Unknown, ERHIAccess::CopySrc) });
	RHICmdList.CopyTexture(Source, Destination, FRHICopyTextureInfo());
	RHICmdList.Transition({
		FRHITransitionInfo(Destination, ERHIAccess::CopyDest, ERHIAccess::SRVMask),
		FRHITransitionInfo(Source, ERHIAccess::CopySrc, ERHIAccess::SRVMask) });
	Pool.Next = 1 - Index;

	FCopiedFrame Frame;
	Frame.Texture = Destination;
	Frame.Size = FIntPoint(SourceDesc.Extent.X, SourceDesc.Extent.Y);
	Frame.Format = SourceDesc.Format;
	Frame.bSRGB = bSRGB;
	return Frame;
}
