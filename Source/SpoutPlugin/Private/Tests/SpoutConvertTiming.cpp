// Copyright (c) 2026 Giovanni Muzio (Kesson)
// SPDX-License-Identifier: MIT
//
// GPU time of the send conversion pass (SpoutSendConvert.h), run as a console command in any process with a real RHI.
// A measurement, not an automation test: timings depend on the machine and its load.
//
//   Spout.Test.ConvertTiming   for 1920x1080 and 3840x2160: a plain copy of an 8-bit frame (what a send without options
//                            costs), and the pass for an 8-bit sRGB source made opaque, a 16-bit float source to 8-bit
//                            sRGB, the same at 50%, and a 10-bit source to 16-bit float linear. Each case is run 10 times
//                            to warm up, then 100 times between GPU timestamps; the median and the 90th percentile are
//                            logged, one line per case: "Spout convert timing: ...".
#include "Misc/AutomationTest.h"
#if SPOUT_WITH_TESTS && PLATFORM_WINDOWS
#include "SpoutModule.h"
#include "SpoutSendConvert.h"
#include "DynamicRHI.h"
#include "HAL/IConsoleManager.h"
#include "Misc/EngineVersionComparison.h"
#include "RenderingThread.h"
#include "RHICommandList.h"
#include "RHIResources.h"

namespace
{
	FTextureRHIRef NewTexture(FRHICommandListImmediate& Cmd, const TCHAR* Name, FIntPoint Size, EPixelFormat Format, bool bSrgb)
	{
		ETextureCreateFlags Flags = ETextureCreateFlags::ShaderResource | ETextureCreateFlags::RenderTargetable;
		if (bSrgb) Flags |= ETextureCreateFlags::SRGB;
		const FRHITextureCreateDesc Desc = FRHITextureCreateDesc::Create2D(Name, Size.X, Size.Y, Format)
			.SetFlags(Flags).SetInitialState(ERHIAccess::SRVMask);
#if UE_VERSION_OLDER_THAN(5, 4, 0)
		return RHICreateTexture(Desc);
#else
		return Cmd.CreateTexture(Desc);
#endif
	}

	struct FTimingCase
	{
		const TCHAR* Name;
		EPixelFormat Source;
		bool bSourceSrgb;
		EPixelFormat Output;
		float Scale;
		SpoutSendConvert::FParams Params;
		/** A plain copy instead of the pass. */
		bool bCopy;
	};

	void RunConvertTiming()
	{
		TArray<FString> Lines;
		ENQUEUE_RENDER_COMMAND(SpoutConvertTiming)([&Lines](FRHICommandListImmediate& Cmd)
		{
			SpoutSendConvert::FParams Opaque; Opaque.AlphaOp = SpoutSendConvert::EAlphaOp::Opaque;
			SpoutSendConvert::FParams Encode; Encode.ColorOp = SpoutSendConvert::EColorOp::LinearToSrgb;
			SpoutSendConvert::FParams Decode; Decode.ColorOp = SpoutSendConvert::EColorOp::SrgbToLinear;
			const FTimingCase Cases[] = {
				{ TEXT("plain copy, 8-bit (no options)"), PF_B8G8R8A8, false, PF_B8G8R8A8, 1.0f, {}, true },
				{ TEXT("pass, 8-bit sRGB to 8-bit, alpha opaque"), PF_B8G8R8A8, true, PF_B8G8R8A8, 1.0f, [&] { SpoutSendConvert::FParams P = Opaque; P.ColorOp = SpoutSendConvert::EColorOp::LinearToSrgb; return P; }(), false },
				{ TEXT("pass, 16-bit float to 8-bit sRGB"), PF_FloatRGBA, false, PF_B8G8R8A8, 1.0f, Encode, false },
				{ TEXT("pass, 16-bit float to 8-bit sRGB at 50%"), PF_FloatRGBA, false, PF_B8G8R8A8, 0.5f, Encode, false },
				{ TEXT("pass, 10-bit to 16-bit float linear"), PF_A2B10G10R10, false, PF_FloatRGBA, 1.0f, Decode, false },
			};
			for (const FIntPoint Size : { FIntPoint(1920, 1080), FIntPoint(3840, 2160) })
			{
				for (const FTimingCase& Case : Cases)
				{
					const FIntPoint OutSize(FMath::RoundToInt(Size.X * Case.Scale), FMath::RoundToInt(Size.Y * Case.Scale));
					const FTextureRHIRef Source = NewTexture(Cmd, TEXT("SpoutTimingSource"), Size, Case.Source, Case.bSourceSrgb);
					const FTextureRHIRef Output = NewTexture(Cmd, TEXT("SpoutTimingOutput"), OutSize, Case.Output, false);
					auto Run = [&]()
					{
						if (Case.bCopy)
						{
							Cmd.Transition({ FRHITransitionInfo(Source, ERHIAccess::SRVMask, ERHIAccess::CopySrc), FRHITransitionInfo(Output, ERHIAccess::Unknown, ERHIAccess::CopyDest) });
							Cmd.CopyTexture(Source, Output, FRHICopyTextureInfo());
							Cmd.Transition({ FRHITransitionInfo(Source, ERHIAccess::CopySrc, ERHIAccess::SRVMask), FRHITransitionInfo(Output, ERHIAccess::CopyDest, ERHIAccess::SRVMask) });
						}
						else
						{
							SpoutSendConvert::Convert(Cmd, Source, ERHIAccess::SRVMask, Output, ERHIAccess::Unknown, ERHIAccess::SRVMask, Case.Params);
						}
					};
					for (int32 I = 0; I < 10; ++I) Run();
					TArray<TPair<FRenderQueryRHIRef, FRenderQueryRHIRef>> Queries;
					for (int32 I = 0; I < 100; ++I)
					{
						FRenderQueryRHIRef Begin = RHICreateRenderQuery(RQT_AbsoluteTime);
						FRenderQueryRHIRef End = RHICreateRenderQuery(RQT_AbsoluteTime);
						Cmd.EndRenderQuery(Begin);
						Run();
						Cmd.EndRenderQuery(End);
						Queries.Add({ Begin, End });
					}
#if UE_VERSION_OLDER_THAN(5, 6, 0)
					Cmd.SubmitCommandsAndFlushGPU();
#else
					Cmd.SubmitAndBlockUntilGPUIdle();
#endif
					TArray<double> Micros;
					for (const TPair<FRenderQueryRHIRef, FRenderQueryRHIRef>& Pair : Queries)
					{
						uint64 A = 0, B = 0;
						if (RHIGetRenderQueryResult(Pair.Key, A, true) && RHIGetRenderQueryResult(Pair.Value, B, true) && B >= A)
						{
							Micros.Add(double(B - A));
						}
					}
					Micros.Sort();
					const double Median = Micros.Num() ? Micros[Micros.Num() / 2] : -1.0;
					const double P90 = Micros.Num() ? Micros[FMath::Min(Micros.Num() - 1, Micros.Num() * 9 / 10)] : -1.0;
					Lines.Add(FString::Printf(TEXT("Spout convert timing: %dx%d -> %dx%d %s: median %.1f us, 90th percentile %.1f us (%d samples)"),
						Size.X, Size.Y, OutSize.X, OutSize.Y, Case.Name, Median, P90, Micros.Num()));
				}
			}
		});
		FlushRenderingCommands();
		UE_LOG(LogSpoutPlugin, Log, TEXT("Spout convert timing: RHI %s, adapter %s"), GDynamicRHI ? GDynamicRHI->GetName() : TEXT("?"), *GRHIAdapterName);
		for (const FString& Line : Lines)
		{
			UE_LOG(LogSpoutPlugin, Log, TEXT("%s"), *Line);
		}
	}

	FAutoConsoleCommand GSpoutTestConvertTiming(
		TEXT("Spout.Test.ConvertTiming"),
		TEXT("Measurement only: GPU time of the send conversion pass and of a plain copy at 1080p and 4K, logged as medians."),
		FConsoleCommandDelegate::CreateStatic(&RunConvertTiming));
}
#endif
