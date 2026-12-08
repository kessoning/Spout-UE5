// Copyright (c) 2026 Giovanni Muzio (Kesson)
// SPDX-License-Identifier: MIT
// Spout plugin for Unreal Engine 5 - https://github.com/kessoning/Spout-UE5

#include "SpoutMediaOutput.h"

#include "Engine/RendererSettings.h"
#include "HAL/IConsoleManager.h"
#include "SpoutMediaBridge.h"
#include "SpoutMediaCapture.h"

#include UE_INLINE_GENERATED_CPP_BY_NAME(SpoutMediaOutput)

USpoutMediaOutput::USpoutMediaOutput()
{
	// As for the Spout Sender actor: a captured viewport holds alpha 0, which receivers would show as empty.
	OutputOptions.Alpha = ESpoutSendAlpha::Auto;
}

FName USpoutMediaOutput::GetEffectiveSenderName() const
{
	return SenderName.IsNone() ? GetFName() : SenderName;
}

bool USpoutMediaOutput::Validate(FString& OutFailureReason) const
{
	if (!Super::Validate(OutFailureReason))
	{
		return false;
	}
	FString Reason;
	if (!SpoutMediaBridge::IsValidSenderName(GetEffectiveSenderName(), &Reason))
	{
		// No closing period: Media Capture appends one when it logs the reason.
		OutFailureReason = FString::Printf(TEXT("Spout Media Output '%s': the sender name is not usable (%s)"), *GetName(), *Reason);
		return false;
	}
	return true;
}

FIntPoint USpoutMediaOutput::GetRequestedSize() const
{
	// The sender takes the captured size; Output Options can resize what it publishes.
	return RequestCaptureSourceSize;
}

EPixelFormat USpoutMediaOutput::GetRequestedPixelFormat() const
{
	// The Media Capture checks the requested format against a captured viewport's back-buffer format, so asking for
	// that format accepts every viewport. The capture publishes the captured texture's own format whatever is asked
	// for here (see GetConversionOperation), converting only the formats Spout cannot share.
	static const TConsoleVariableData<int32>* const CVarBackBufferFormat =
		IConsoleManager::Get().FindTConsoleVariableDataInt(TEXT("r.DefaultBackBufferPixelFormat"));
	if (!CVarBackBufferFormat)
	{
		return PF_B8G8R8A8;
	}
	return EDefaultBackBufferPixelFormat::Convert2PixelFormat(EDefaultBackBufferPixelFormat::FromInt(CVarBackBufferFormat->GetValueOnAnyThread()));
}

EMediaCaptureConversionOperation USpoutMediaOutput::GetConversionOperation(EMediaCaptureSourceType InSourceType) const
{
	// The capture sends from its own render pass, straight from the captured texture.
	return EMediaCaptureConversionOperation::CUSTOM;
}

UMediaCapture* USpoutMediaOutput::CreateMediaCaptureImpl()
{
	UMediaCapture* Capture = NewObject<USpoutMediaCapture>();
	Capture->SetMediaOutput(this);
	return Capture;
}
