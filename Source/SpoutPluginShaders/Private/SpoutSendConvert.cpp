// Copyright (c) 2026 Giovanni Muzio (Kesson)
// SPDX-License-Identifier: MIT
// Spout plugin for Unreal Engine 5 - https://github.com/kessoning/Spout-UE5

#include "SpoutSendConvert.h"

#include "DataDrivenShaderPlatformInfo.h"
#include "GlobalShader.h"
#include "PixelShaderUtils.h"
#include "RHICommandList.h"
#include "RHIStaticStates.h"
#include "ShaderParameterStruct.h"

namespace
{
	class FSpoutSendConvertPS final : public FGlobalShader
	{
	public:
		DECLARE_GLOBAL_SHADER(FSpoutSendConvertPS);
		SHADER_USE_PARAMETER_STRUCT(FSpoutSendConvertPS, FGlobalShader);

		BEGIN_SHADER_PARAMETER_STRUCT(FParameters, )
			SHADER_PARAMETER_TEXTURE(Texture2D, SourceTexture)
			SHADER_PARAMETER_SAMPLER(SamplerState, SourceSampler)
			SHADER_PARAMETER(FVector4f, SourceRect)
			SHADER_PARAMETER(FVector2f, SourceInvSize)
			SHADER_PARAMETER(FVector2f, OutputSize)
			SHADER_PARAMETER(uint32, ColorOp)
			SHADER_PARAMETER(uint32, AlphaOp)
			SHADER_PARAMETER(uint32, bFlipVertically)
			SHADER_PARAMETER(int32, TapCount)
		END_SHADER_PARAMETER_STRUCT()

		static bool ShouldCompilePermutation(const FGlobalShaderPermutationParameters& Parameters)
		{
			return IsFeatureLevelSupported(Parameters.Platform, ERHIFeatureLevel::SM5);
		}
	};

	IMPLEMENT_GLOBAL_SHADER(FSpoutSendConvertPS, "/Plugin/SpoutPlugin/Private/SpoutSendConvert.usf", "MainPS", SF_Pixel);

	class FSpoutReceivedAlphaPS final : public FGlobalShader
	{
	public:
		DECLARE_GLOBAL_SHADER(FSpoutReceivedAlphaPS);
		SHADER_USE_PARAMETER_STRUCT(FSpoutReceivedAlphaPS, FGlobalShader);
		using FParameters = FEmptyShaderParameters;

		static bool ShouldCompilePermutation(const FGlobalShaderPermutationParameters& Parameters)
		{
			return IsFeatureLevelSupported(Parameters.Platform, ERHIFeatureLevel::SM5);
		}
	};

	IMPLEMENT_GLOBAL_SHADER(FSpoutReceivedAlphaPS, "/Plugin/SpoutPlugin/Private/SpoutSendConvert.usf", "AlphaPS", SF_Pixel);

	/** The most taps per axis a reduction averages: enough to filter a reduction to an eighth of the size. */
	constexpr int32 MaxTapsPerAxis = 8;
}

bool SpoutSendConvert::Convert(FRHICommandList& RHICmdList,
	FRHITexture* Source, ERHIAccess SourceBefore,
	FRHITexture* Destination, ERHIAccess DestinationBefore, ERHIAccess DestinationAfter,
	const FParams& Params)
{
	check(IsInRenderingThread());
	if (!Source || !Destination || Source == Destination)
	{
		return false;
	}
	const FIntPoint SourceSize = Source->GetSizeXY();
	const FIntPoint DestinationSize = Destination->GetSizeXY();
	if (SourceSize.X <= 0 || SourceSize.Y <= 0 || DestinationSize.X <= 0 || DestinationSize.Y <= 0)
	{
		return false;
	}
	FGlobalShaderMap* ShaderMap = GetGlobalShaderMap(GMaxRHIFeatureLevel);
	if (!ShaderMap)
	{
		return false;
	}
	TShaderMapRef<FSpoutSendConvertPS> PixelShader(ShaderMap);
	if (!PixelShader.IsValid())
	{
		return false;
	}

	// Same size: one exact Load per pixel. Otherwise enough taps per axis to cover the footprint of a reduction.
	int32 TapCount = 0;
	if (SourceSize != DestinationSize)
	{
		const double Ratio = FMath::Max(double(SourceSize.X) / DestinationSize.X, double(SourceSize.Y) / DestinationSize.Y);
		TapCount = FMath::Clamp(static_cast<int32>(FMath::CeilToInt(Ratio - 1e-6)), 1, MaxTapsPerAxis);
	}

	FSpoutSendConvertPS::FParameters Parameters;
	Parameters.SourceTexture = Source;
	Parameters.SourceSampler = TStaticSamplerState<SF_Bilinear, AM_Clamp, AM_Clamp, AM_Clamp>::GetRHI();
	Parameters.SourceRect = FVector4f(0.0f, 0.0f, float(SourceSize.X), float(SourceSize.Y));
	Parameters.SourceInvSize = FVector2f(1.0f / float(SourceSize.X), 1.0f / float(SourceSize.Y));
	Parameters.OutputSize = FVector2f(float(DestinationSize.X), float(DestinationSize.Y));
	Parameters.ColorOp = static_cast<uint32>(Params.ColorOp);
	Parameters.AlphaOp = static_cast<uint32>(Params.AlphaOp);
	Parameters.bFlipVertically = Params.bFlipVertically ? 1u : 0u;
	Parameters.TapCount = TapCount;

	RHICmdList.Transition({
		FRHITransitionInfo(Source, SourceBefore, ERHIAccess::SRVGraphics),
		FRHITransitionInfo(Destination, DestinationBefore, ERHIAccess::RTV) });
	// Every destination pixel is written, so nothing is loaded.
	FRHIRenderPassInfo PassInfo(Destination, ERenderTargetActions::DontLoad_Store);
	RHICmdList.BeginRenderPass(PassInfo, TEXT("SpoutSendConvert"));
	FPixelShaderUtils::DrawFullscreenPixelShader(RHICmdList, ShaderMap, PixelShader, Parameters,
		FIntRect(0, 0, DestinationSize.X, DestinationSize.Y));
	RHICmdList.EndRenderPass();
	RHICmdList.Transition({
		FRHITransitionInfo(Source, ERHIAccess::SRVGraphics, ERHIAccess::SRVMask),
		FRHITransitionInfo(Destination, ERHIAccess::RTV, DestinationAfter) });
	return true;
}

bool SpoutSendConvert::ApplyReceivedAlpha(FRHICommandList& RHICmdList, FRHITexture* Texture,
	ERHIAccess Before, ERHIAccess After, EReceivedAlphaOp Op)
{
	check(IsInRenderingThread());
	if (!Texture)
	{
		return false;
	}
	const FIntPoint Size = Texture->GetSizeXY();
	if (Size.X <= 0 || Size.Y <= 0)
	{
		return false;
	}
	FGlobalShaderMap* ShaderMap = GetGlobalShaderMap(GMaxRHIFeatureLevel);
	if (!ShaderMap)
	{
		return false;
	}
	TShaderMapRef<FSpoutReceivedAlphaPS> PixelShader(ShaderMap);
	if (!PixelShader.IsValid())
	{
		return false;
	}
	// Alpha only. The shader writes alpha 1: kept as it is to ignore alpha, or weighted by one minus the texel's own
	// alpha (and the texel's alpha by zero) to invert it.
	FRHIBlendState* BlendState = Op == EReceivedAlphaOp::Invert
		? TStaticBlendState<CW_ALPHA, BO_Add, BF_One, BF_Zero, BO_Add, BF_InverseDestAlpha, BF_Zero>::GetRHI()
		: TStaticBlendState<CW_ALPHA>::GetRHI();

	RHICmdList.Transition(FRHITransitionInfo(Texture, Before, ERHIAccess::RTV));
	FRHIRenderPassInfo PassInfo(Texture, ERenderTargetActions::Load_Store);
	RHICmdList.BeginRenderPass(PassInfo, TEXT("SpoutReceivedAlpha"));
	FPixelShaderUtils::DrawFullscreenPixelShader(RHICmdList, ShaderMap, PixelShader, FSpoutReceivedAlphaPS::FParameters(),
		FIntRect(0, 0, Size.X, Size.Y), BlendState);
	RHICmdList.EndRenderPass();
	RHICmdList.Transition(FRHITransitionInfo(Texture, ERHIAccess::RTV, After));
	return true;
}
