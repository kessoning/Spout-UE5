// Copyright (c) 2026 Giovanni Muzio (Kesson)
// SPDX-License-Identifier: MIT
//
// Output options on the viewport sources, run as a console command in a -game process (a viewport needs a presented
// window, which an automation test does not have). Not an automation test.
//
//   Spout.Test.ViewportOptions   sends the game viewport under five names in the same frames: Game Viewport Only plain,
//                              flipped to 8-bit and opaque, and at 50%; Game Viewport (Whole Window) plain, and as
//                              16-bit float linear with alpha inverted. Then it stops sending, receives all five in this
//                              process from the same presented frame, and compares each converted stream with its plain
//                              one texel by texel. Ends the process when done or after 60 s.
//   Spout.Test.ReceiveStats      <name> <seconds>: waits, receives one sender in this process and logs its size, format
//                              and pixel statistics (mean colour, alpha range, distinct colours), then ends the process.
//
// It logs one line "Spout check result: check=ViewportOptions outcome=<PASS|FAIL> ..." and one "Spout check failure:" line per
// failed condition.
#include "Misc/AutomationTest.h"
#if SPOUT_WITH_TESTS && PLATFORM_WINDOWS
#include "SpoutBPFunctionLibrary.h"
#include "SpoutD3DContext.h"
#include "SpoutModule.h"
#include "SpoutStreamRegistry.h"
#include "Containers/Ticker.h"
#include "Engine/Engine.h"
#include "Engine/GameViewportClient.h"
#include "Engine/Texture2D.h"
#include "HAL/IConsoleManager.h"
#include "Misc/Guid.h"
#include "RenderingThread.h"
#include "RHICommandList.h"
#include "TextureResource.h"
#include "UnrealClient.h"
#include "UnrealEngine.h"

namespace
{
	struct FOptionsStream
	{
		FName Name;
		ESpoutSendTextureFrom From = ESpoutSendTextureFrom::GameViewportOnly;
		FSpoutSendOptions Options;
		UTexture2D* Texture = nullptr;
		UMaterialInstanceDynamic* Material = nullptr;
		FIntPoint Size = FIntPoint::ZeroValue;
		TArray<FLinearColor> Linear;
		TArray<FFloat16Color> Half;
	};

	/** Every texel of a received texture: halves for 16-bit float, otherwise floats of the stored codes. */
	void ReadTexels(FOptionsStream& Stream)
	{
		FTextureResource* Resource = Stream.Texture ? Stream.Texture->GetResource() : nullptr;
		FRHITexture* RHI = Resource ? Resource->GetTextureRHI() : nullptr;
		if (!RHI) return;
		Stream.Size = FIntPoint(RHI->GetDesc().Extent.X, RHI->GetDesc().Extent.Y);
		const EPixelFormat Format = RHI->GetFormat();
		const bool bHalf = Format == PF_FloatRGBA;
		// 8-bit texels are read as bytes: a read into floats would apply the sRGB decode of an FColor.
		const bool bBytes = Format == PF_B8G8R8A8 || Format == PF_R8G8B8A8;
		TArray<FColor> Bytes;
		FOptionsStream* Target = &Stream;
		ENQUEUE_RENDER_COMMAND(SpoutTestOptionsRead)([RHI, bHalf, bBytes, Target, &Bytes](FRHICommandListImmediate& Cmd)
		{
			const FIntRect Rect(0, 0, Target->Size.X, Target->Size.Y);
			Cmd.Transition(FRHITransitionInfo(RHI, ERHIAccess::Unknown, ERHIAccess::CopySrc));
			if (bHalf)
			{
				Cmd.ReadSurfaceFloatData(RHI, Rect, Target->Half, CubeFace_PosX, 0, 0);
			}
			else
			{
				FReadSurfaceDataFlags Flags(bBytes ? RCM_UNorm : RCM_MinMax);
				Flags.SetLinearToGamma(false);
				if (bBytes) Cmd.ReadSurfaceData(RHI, Rect, Bytes, Flags);
				else Cmd.ReadSurfaceData(RHI, Rect, Target->Linear, Flags);
			}
			Cmd.Transition(FRHITransitionInfo(RHI, ERHIAccess::CopySrc, ERHIAccess::SRVMask));
		});
		FlushRenderingCommands();
		for (const FColor& C : Bytes)
		{
			Stream.Linear.Add(FLinearColor(C.R / 255.0f, C.G / 255.0f, C.B / 255.0f, C.A / 255.0f));
		}
	}

	double SrgbDecode(double Encoded)
	{
		return Encoded <= 0.04045 ? Encoded / 12.92 : FMath::Pow((Encoded + 0.055) / 1.055, 2.4);
	}

	struct FViewportOptionsCheck
	{
		TArray<FOptionsStream> Streams;
		int32 Ticks = 0;
		double Deadline = 0.0;
		TArray<FString> Failures;
		TArray<FString> Verified;
		FTSTicker::FDelegateHandle Ticker;

		/** Sends for a while, then receives and compares. False ends the ticker. */
		bool Tick()
		{
			if (FPlatformTime::Seconds() > Deadline)
			{
				Failures.Add(TEXT("the check's 60 s bound passed"));
				Finish();
				return false;
			}
			++Ticks;
			// About a second of frames, so every stream has been created and the window has settled; the last send is
			// the frame all of them hold when they are received below.
			if (Ticks <= 60)
			{
				for (const FOptionsStream& Stream : Streams)
				{
					if (!USpoutBPFunctionLibrary::SpoutSenderWithOptions(Stream.Name, Stream.From, nullptr, Stream.Options))
					{
						Failures.Add(FString::Printf(TEXT("the send of '%s' was refused"), *Stream.Name.ToString()));
						Finish();
						return false;
					}
				}
				return true;
			}
			if (Ticks < 63)
			{
				// Two presents with nothing sent: the last sent frame is published for every name.
				return true;
			}
			for (FOptionsStream& Stream : Streams)
			{
				USpoutBPFunctionLibrary::SpoutReceiver(Stream.Name, nullptr, NAME_None, Stream.Material, Stream.Texture, nullptr, ESpoutColorSpace::Linear, false);
				FlushRenderingCommands();
				ReadTexels(Stream);
				if (Stream.Linear.Num() == 0 && Stream.Half.Num() == 0)
				{
					Failures.Add(FString::Printf(TEXT("nothing was received from '%s'"), *Stream.Name.ToString()));
				}
			}
			if (Failures.Num() == 0)
			{
				Verify();
			}
			Finish();
			return false;
		}

		DXGI_FORMAT PublishedFormat(const FOptionsStream& Stream) const
		{
			const TSharedPtr<FSpoutSenderEntry> Entry = FSpoutStreamRegistry::Get().FindSender(Stream.Name);
			return Entry ? Entry->SharedFormat : DXGI_FORMAT_UNKNOWN;
		}

		void Verify()
		{
			const FOptionsStream& Plain = Streams[0];
			const FOptionsStream& Flipped = Streams[1];
			const FOptionsStream& Half = Streams[2];
			const FOptionsStream& PlainWhole = Streams[3];
			const FOptionsStream& FloatWhole = Streams[4];

			// Game Viewport Only, flipped, 8-bit, opaque: each texel is the plain stream's mirrored texel, as 8-bit.
			if (PublishedFormat(Flipped) != DXGI_FORMAT_B8G8R8A8_UNORM) Failures.Add(TEXT("flipped: not published as BGRA8"));
			if (Flipped.Size != Plain.Size)
			{
				Failures.Add(FString::Printf(TEXT("flipped: %dx%d, plain %dx%d"), Flipped.Size.X, Flipped.Size.Y, Plain.Size.X, Plain.Size.Y));
			}
			else
			{
				int32 Misses = 0, Distinct = 0;
				FString First;
				const FLinearColor Corner = Plain.Linear.Num() ? Plain.Linear[0] : FLinearColor();
				for (int32 Y = 0; Y < Plain.Size.Y; ++Y)
				for (int32 X = 0; X < Plain.Size.X; ++X)
				{
					const FLinearColor& S = Plain.Linear[(Plain.Size.Y - 1 - Y) * Plain.Size.X + X];
					const FLinearColor& G = Flipped.Linear[Y * Plain.Size.X + X];
					Distinct += S != Corner ? 1 : 0;
					auto Near8 = [](float Got, float Want) { return FMath::Abs(Got - Want) <= 0.5f / 255.0f + 1e-4f; };
					const bool bOk = Near8(G.R, S.R) && Near8(G.G, S.G) && Near8(G.B, S.B) && G.A == 1.0f;
					if (!bOk && Misses++ == 0) First = FString::Printf(TEXT("(%d,%d) plain %s, flipped %s"), X, Y, *S.ToString(), *G.ToString());
				}
				if (Distinct == 0) Failures.Add(TEXT("the viewport image is uniform, so it cannot show a flip"));
				if (Misses) Failures.Add(FString::Printf(TEXT("flipped: %d texels differ; first %s"), Misses, *First));
				else Verified.Add(FString::Printf(TEXT("flipped 8-bit opaque %dx%d"), Plain.Size.X, Plain.Size.Y));
			}

			// Game Viewport Only at 50%: half the size, published as the viewport's format.
			const FIntPoint HalfWant(FMath::RoundToInt(Plain.Size.X * 0.5f), FMath::RoundToInt(Plain.Size.Y * 0.5f));
			if (Half.Size != HalfWant || PublishedFormat(Half) != PublishedFormat(Plain))
			{
				Failures.Add(FString::Printf(TEXT("50%%: %dx%d format %d, want %dx%d format %d"), Half.Size.X, Half.Size.Y, int32(PublishedFormat(Half)),
					HalfWant.X, HalfWant.Y, int32(PublishedFormat(Plain))));
			}
			else
			{
				Verified.Add(FString::Printf(TEXT("50%% %dx%d"), Half.Size.X, Half.Size.Y));
			}

			// Whole window as 16-bit float with alpha inverted: the exact sRGB decode of the plain stream, 1 - alpha.
			if (PublishedFormat(FloatWhole) != DXGI_FORMAT_R16G16B16A16_FLOAT) Failures.Add(TEXT("whole window: not published as RGBA16F"));
			if (FloatWhole.Size != PlainWhole.Size || FloatWhole.Half.Num() != PlainWhole.Linear.Num())
			{
				Failures.Add(FString::Printf(TEXT("whole window: %dx%d, plain %dx%d"), FloatWhole.Size.X, FloatWhole.Size.Y, PlainWhole.Size.X, PlainWhole.Size.Y));
			}
			else
			{
				int32 Misses = 0;
				double Worst = 0.0;
				FString First;
				for (int32 I = 0; I < PlainWhole.Linear.Num(); ++I)
				{
					const FLinearColor& S = PlainWhole.Linear[I];
					const FFloat16Color& G = FloatWhole.Half[I];
					const double Want[3] = { SrgbDecode(S.R), SrgbDecode(S.G), SrgbDecode(S.B) };
					const double Got[3] = { G.R.GetFloat(), G.G.GetFloat(), G.B.GetFloat() };
					bool bOk = FMath::Abs(G.A.GetFloat() - (1.0f - S.A)) <= 1e-3;
					for (int32 C = 0; C < 3; ++C)
					{
						const double Err = FMath::Abs(Got[C] - Want[C]);
						Worst = FMath::Max(Worst, Err);
						bOk &= Err <= FMath::Max(5e-4, 2e-3 * Want[C]);
					}
					if (!bOk && Misses++ == 0) First = FString::Printf(TEXT("texel %d plain %s, float %f,%f,%f,%f"), I, *S.ToString(), Got[0], Got[1], Got[2], G.A.GetFloat());
				}
				if (Misses) Failures.Add(FString::Printf(TEXT("whole window: %d texels differ; first %s"), Misses, *First));
				else Verified.Add(FString::Printf(TEXT("whole window 16-bit float linear %dx%d, largest error %.3g"), PlainWhole.Size.X, PlainWhole.Size.Y, Worst));
			}
		}

		void Finish()
		{
			for (FOptionsStream& Stream : Streams)
			{
				USpoutBPFunctionLibrary::CloseReceiver(Stream.Name, Stream.Texture, Stream.Material);
				USpoutBPFunctionLibrary::CloseSender(Stream.Name);
			}
			FlushRenderingCommands();
			for (const FString& Failure : Failures)
			{
				UE_LOG(LogSpoutPlugin, Log, TEXT("Spout check failure: check=ViewportOptions: %s"), *Failure);
			}
			UE_LOG(LogSpoutPlugin, Log, TEXT("Spout check result: check=ViewportOptions outcome=%s verified=[%s]"),
				Failures.Num() == 0 ? TEXT("PASS") : TEXT("FAIL"), *FString::Join(Verified, TEXT("; ")));
			RequestEngineExit(TEXT("Spout.Test.ViewportOptions finished"));
		}
	};
	TSharedPtr<FViewportOptionsCheck> GViewportOptionsCheck;

	void StartViewportOptionsCheck()
	{
		if (GViewportOptionsCheck.IsValid())
		{
			return;
		}
		FSpoutD3DContext::Get().InitializeIfNeeded();
		if (!GEngine || !GEngine->GameViewport || !GEngine->GameViewport->Viewport)
		{
			UE_LOG(LogSpoutPlugin, Log, TEXT("Spout check failure: check=ViewportOptions: no game viewport: run this command in a -game process"));
			UE_LOG(LogSpoutPlugin, Log, TEXT("Spout check result: check=ViewportOptions outcome=FAIL started=0"));
			RequestEngineExit(TEXT("Spout.Test.ViewportOptions could not start"));
			return;
		}
		GViewportOptionsCheck = MakeShared<FViewportOptionsCheck>();
		FViewportOptionsCheck& Check = *GViewportOptionsCheck;
		const FString Id = FGuid::NewGuid().ToString(EGuidFormats::Digits);
		auto Add = [&Check, &Id](const TCHAR* What, ESpoutSendTextureFrom From) -> FSpoutSendOptions&
		{
			FOptionsStream& Stream = Check.Streams.AddDefaulted_GetRef();
			Stream.Name = FName(*FString::Printf(TEXT("SpoutTestOptions_%s_%s"), What, *Id));
			Stream.From = From;
			return Stream.Options;
		};
		Add(TEXT("Plain"), ESpoutSendTextureFrom::GameViewportOnly);
		FSpoutSendOptions& Flipped = Add(TEXT("Flipped"), ESpoutSendTextureFrom::GameViewportOnly);
		Flipped.bFlipVertically = true;
		Flipped.PublishAs = ESpoutSendFormat::Bgra8;
		Flipped.Alpha = ESpoutSendAlpha::Opaque;
		FSpoutSendOptions& Half = Add(TEXT("Half"), ESpoutSendTextureFrom::GameViewportOnly);
		Half.Size = ESpoutSendSize::Percentage;
		Half.SizePercentage = 50.0f;
		Add(TEXT("PlainWhole"), ESpoutSendTextureFrom::GameViewport);
		FSpoutSendOptions& FloatWhole = Add(TEXT("FloatWhole"), ESpoutSendTextureFrom::GameViewport);
		FloatWhole.PublishAs = ESpoutSendFormat::Rgba16Float;
		FloatWhole.Alpha = ESpoutSendAlpha::Invert;
		Check.Deadline = FPlatformTime::Seconds() + 60.0;
		// Something other than a cleared frame in the back buffer, for the whole check.
		GEngine->AddOnScreenDebugMessage(static_cast<uint64>(0x5370742), 600.0f, FColor::Cyan, TEXT("SPOUT VIEWPORT OPTIONS CHECK: plain and converted streams of one frame, compared texel by texel"));
		Check.Ticker = FTSTicker::GetCoreTicker().AddTicker(FTickerDelegate::CreateLambda([](float)
		{
			return GViewportOptionsCheck.IsValid() && GViewportOptionsCheck->Tick();
		}));
	}

	// Spout.Test.ReceiveStats <name> <seconds>: waits, receives the named sender once in this process (Async Receive, Color
	// Space Auto) and logs its size, format and pixel statistics, then exits. For a level whose streams are checked by
	// content (a camera sender rendering a scene, for example) rather than texel by texel.
	struct FReceiveStatsCheck
	{
		FOptionsStream Stream;
		double Due = 0.0;
		FTSTicker::FDelegateHandle Ticker;

		bool Tick()
		{
			if (FPlatformTime::Seconds() < Due)
			{
				return true;
			}
			// The Spout Receiver actor's defaults (Color Space Auto, Async Receive), so a session the level's actors opened is
			// joined, not refused. 8-bit texels are read as the bytes published either way.
			USpoutBPFunctionLibrary::SpoutReceiver(Stream.Name, nullptr, NAME_None, Stream.Material, Stream.Texture, nullptr, ESpoutColorSpace::Auto, true);
			FlushRenderingCommands();
			ReadTexels(Stream);
			const int32 Count = Stream.Linear.Num() + Stream.Half.Num();
			FLinearColor Sum(0, 0, 0, 0);
			float AlphaMin = 1e9f, AlphaMax = -1e9f;
			TSet<uint32> Distinct;
			for (int32 I = 0; I < Count; ++I)
			{
				const FLinearColor C = Stream.Linear.Num() ? Stream.Linear[I] : Stream.Half[I].GetFloats();
				Sum += C;
				AlphaMin = FMath::Min(AlphaMin, C.A);
				AlphaMax = FMath::Max(AlphaMax, C.A);
				if (Distinct.Num() < 4096) Distinct.Add(C.ToFColor(false).ToPackedARGB());
			}
			const FLinearColor Mean = Count ? Sum / float(Count) : FLinearColor::Black;
			const TSharedPtr<FSpoutReceiverEntry> Entry = FSpoutStreamRegistry::Get().FindReceiver(Stream.Name);
			UE_LOG(LogSpoutPlugin, Log, TEXT("Spout check result: check=ReceiveStats outcome=%s name='%s' size=%dx%d texels=%d mean=(%.4f, %.4f, %.4f) alpha=[%.4f, %.4f] distinct=%d%s"),
				Count > 0 ? TEXT("PASS") : TEXT("FAIL"), *Stream.Name.ToString(), Stream.Size.X, Stream.Size.Y, Count, Mean.R, Mean.G, Mean.B,
				Count ? AlphaMin : 0.0f, Count ? AlphaMax : 0.0f, Distinct.Num(), Distinct.Num() >= 4096 ? TEXT(" or more") : TEXT(""));
			USpoutBPFunctionLibrary::CloseReceiver(Stream.Name, Stream.Texture, Stream.Material);
			FlushRenderingCommands();
			RequestEngineExit(TEXT("Spout.Test.ReceiveStats finished"));
			return false;
		}
	};
	TSharedPtr<FReceiveStatsCheck> GReceiveStatsCheck;

	void StartReceiveStats(const TArray<FString>& Args)
	{
		if (GReceiveStatsCheck.IsValid() || Args.Num() == 0)
		{
			return;
		}
		// The last argument is the wait in seconds when it is a number; the others are the name (it may have spaces).
		TArray<FString> NameParts = Args;
		double Seconds = 5.0;
		if (NameParts.Num() > 1 && NameParts.Last().IsNumeric())
		{
			Seconds = FCString::Atod(*NameParts.Last());
			NameParts.Pop();
		}
		GReceiveStatsCheck = MakeShared<FReceiveStatsCheck>();
		GReceiveStatsCheck->Stream.Name = FName(*FString::Join(NameParts, TEXT(" ")));
		GReceiveStatsCheck->Due = FPlatformTime::Seconds() + Seconds;
		GReceiveStatsCheck->Ticker = FTSTicker::GetCoreTicker().AddTicker(FTickerDelegate::CreateLambda([](float)
		{
			return GReceiveStatsCheck.IsValid() && GReceiveStatsCheck->Tick();
		}));
	}

	FAutoConsoleCommand GSpoutTestReceiveStats(
		TEXT("Spout.Test.ReceiveStats"),
		TEXT("Correctness run only: Spout.Test.ReceiveStats <sender name> <seconds>. Waits, receives the sender once in this process, logs its size, format and pixel statistics, then exits."),
		FConsoleCommandWithArgsDelegate::CreateStatic(&StartReceiveStats));

	FAutoConsoleCommand GSpoutTestViewportOptions(
		TEXT("Spout.Test.ViewportOptions"),
		TEXT("Correctness run only: sends the game viewport plain and with output options in the same frames, receives them in this process and compares them, then exits. -game processes only."),
		FConsoleCommandDelegate::CreateStatic(&StartViewportOptionsCheck));
}
#endif
