// Copyright (c) 2026 Giovanni Muzio (Kesson)
// SPDX-License-Identifier: MIT
// Spout plugin for Unreal Engine 5 - https://github.com/kessoning/Spout-UE5

// Output options of a sender, the alpha option of a receiver and the camera sender, with real transfers through this
// process: a render target is sent with options, received back synchronously with Color Space Linear (no decode), and
// its texels read. Covered:
//   plan        which options convert and how, for each kind of source (no GPU)
//   pacer       the frame-rate cap's spacing on simulated clocks (no GPU)
//   defaults    default options publish exactly what Spout Sender publishes, with no pass
//   alpha       Opaque, Invert and Premultiply on an 8-bit render target
//   colour      16-bit float to 8-bit sRGB display values, 8-bit sRGB to 16-bit float linear, and an exact round trip of
//               every 8-bit code through an sRGB render target's view
//   size        fixed and percentage sizes, a filtered reduction, and the vertical flip
//   cap         a frame the cap skips is accepted and publishes nothing
//   receive     Alpha Ignore and Invert on the received texture and the output target, and the per-session rule
//   camera      the camera component and the actor's Camera source publish at the camera's aspect ratio; Paused
// Viewport sources with options need a presented window and are checked by hand.
#include "Misc/AutomationTest.h"
#if SPOUT_WITH_TESTS && PLATFORM_WINDOWS
#include "SpoutBPFunctionLibrary.h"
#include "SpoutCameraCapture.h"
#include "SpoutCameraSenderComponent.h"
#include "SpoutSendConversion.h"
#include "SpoutSender.h"
#include "SpoutSenderActor.h"
#include "SpoutSenderRegistry.h"
#include "SpoutSettings.h"
#include "SpoutSyncEvent.h"
#include "Camera/CameraActor.h"
#include "Containers/StringConv.h"
#include "Camera/CameraComponent.h"
#include "Engine/Texture2D.h"
#include "Engine/TextureRenderTarget2D.h"
#include "Engine/World.h"
#include "HAL/PlatformProcess.h"
#include "Misc/Guid.h"
#include "RenderingThread.h"
#include "RHICommandList.h"
#include "Misc/EngineVersionComparison.h"
#include "TextureResource.h"
#include "UObject/Package.h"
#include "UObject/StrongObjectPtr.h"

#define SPOUT_OPTIONS_FLAGS (EAutomationTestFlags::EditorContext | EAutomationTestFlags::CommandletContext | EAutomationTestFlags::EngineFilter)

namespace SpoutSendOptionsTests
{
	FName UniqueName(const TCHAR* What)
	{
		return FName(*FString::Printf(TEXT("SpoutOptions_%s_%s"), What, *FGuid::NewGuid().ToString(EGuidFormats::Digits)));
	}

	double Encode(double Linear)
	{
		Linear = FMath::Clamp(Linear, 0.0, 1.0);
		return Linear <= 0.0031308 ? 12.92 * Linear : 1.055 * FMath::Pow(Linear, 1.0 / 2.4) - 0.055;
	}

	double Decode(double Encoded)
	{
		return Encoded <= 0.04045 ? Encoded / 12.92 : FMath::Pow((Encoded + 0.055) / 1.055, 2.4);
	}

	UTextureRenderTarget2D* NewTarget(int32 W, int32 H, EPixelFormat Format, bool bForceLinearGamma)
	{
		UTextureRenderTarget2D* Target = NewObject<UTextureRenderTarget2D>(GetTransientPackage());
		Target->InitCustomFormat(W, H, Format, bForceLinearGamma);
		Target->UpdateResourceImmediate(true);
		return Target;
	}

	/** Writes raw texels (BytesPerTexel each, rows tightly packed) into a render target. */
	void Upload(UTextureRenderTarget2D* Target, const TArray<uint8>& Bytes, int32 BytesPerTexel)
	{
		FTextureRenderTargetResource* Resource = Target->GameThread_GetRenderTargetResource();
		const int32 W = Target->SizeX, H = Target->SizeY;
		ENQUEUE_RENDER_COMMAND(SpoutOptionsTestUpload)([Resource, W, H, Bytes, BytesPerTexel](FRHICommandListImmediate& Cmd)
		{
			Cmd.UpdateTexture2D(Resource->GetRenderTargetTexture(), 0, FUpdateTextureRegion2D(0, 0, 0, 0, W, H), W * BytesPerTexel, Bytes.GetData());
		});
		FlushRenderingCommands();
	}

	/** 8-bit texels for an R8G8B8A8 or B8G8R8A8 render target, from colours. */
	TArray<uint8> Pack8(const TArray<FColor>& Colors, EPixelFormat Format)
	{
		TArray<uint8> Bytes;
		Bytes.Reserve(Colors.Num() * 4);
		for (const FColor& C : Colors)
		{
			if (Format == PF_B8G8R8A8) { Bytes.Add(C.B); Bytes.Add(C.G); Bytes.Add(C.R); Bytes.Add(C.A); }
			else { Bytes.Add(C.R); Bytes.Add(C.G); Bytes.Add(C.B); Bytes.Add(C.A); }
		}
		return Bytes;
	}

	FRHITexture* TextureOf(UTexture* Texture)
	{
		if (UTextureRenderTarget2D* Target = Cast<UTextureRenderTarget2D>(Texture))
		{
			FTextureRenderTargetResource* Resource = Target->GameThread_GetRenderTargetResource();
			return Resource ? Resource->GetRenderTargetTexture() : nullptr;
		}
		FTextureResource* Resource = Texture ? Texture->GetResource() : nullptr;
		return Resource ? Resource->GetTextureRHI() : nullptr;
	}

	struct FTexels
	{
		int32 W = 0, H = 0;
		TArray<FColor> Bytes;
		TArray<FFloat16Color> Half;
	};

	FTexels Read(UTexture* Texture)
	{
		FTexels Out;
		FRHITexture* RHI = TextureOf(Texture);
		if (!RHI) return Out;
		Out.W = RHI->GetDesc().Extent.X; Out.H = RHI->GetDesc().Extent.Y;
		const bool bHalf = RHI->GetFormat() == PF_FloatRGBA;
		FTexels* Target = &Out;
		ENQUEUE_RENDER_COMMAND(SpoutOptionsTestRead)([RHI, bHalf, Target](FRHICommandListImmediate& Cmd)
		{
			const FIntRect Rect(0, 0, Target->W, Target->H);
			Cmd.Transition(FRHITransitionInfo(RHI, ERHIAccess::Unknown, ERHIAccess::CopySrc));
			if (bHalf)
			{
				Cmd.ReadSurfaceFloatData(RHI, Rect, Target->Half, CubeFace_PosX, 0, 0);
			}
			else
			{
				FReadSurfaceDataFlags Flags(RCM_UNorm);
				Flags.SetLinearToGamma(false);
				Cmd.ReadSurfaceData(RHI, Rect, Target->Bytes, Flags);
			}
			Cmd.Transition(FRHITransitionInfo(RHI, ERHIAccess::CopySrc, ERHIAccess::SRVMask));
		});
		FlushRenderingCommands();
		return Out;
	}

	bool SendWith(const FName& Name, UTextureRenderTarget2D* Source, const FSpoutSendOptions& Options)
	{
		const bool bAccepted = USpoutBPFunctionLibrary::SpoutSenderWithOptions(Name, ESpoutSendTextureFrom::TextureRenderTarget2D, Source, Options);
		FlushRenderingCommands();
		return bAccepted;
	}

	/** Receives the name synchronously with Color Space Linear, so the received texels are the published ones. */
	UTexture2D* Receive(const FName& Name, ESpoutReceiveAlpha Alpha = ESpoutReceiveAlpha::Use, UTextureRenderTarget2D* Output = nullptr)
	{
		UTexture2D* Texture = nullptr;
		const bool bAccepted = USpoutBPFunctionLibrary::SpoutReceiverWithMaterial(Name, nullptr, NAME_None, Texture, Output, ESpoutColorSpace::Linear, false, Alpha);
		FlushRenderingCommands();
		return bAccepted ? Texture : nullptr;
	}

	void CloseBoth(const FName& Name, UTexture2D*& Texture)
	{
		UMaterialInstanceDynamic* NoMaterial = nullptr;
		USpoutBPFunctionLibrary::CloseReceiver(Name, Texture, NoMaterial);
		USpoutBPFunctionLibrary::CloseSender(Name);
		FlushRenderingCommands();
	}

	/** Every combination of four values, so each channel and alpha takes many values. */
	TArray<FColor> Pattern(int32 W, int32 H)
	{
		TArray<FColor> Colors;
		for (int32 Y = 0; Y < H; ++Y)
		for (int32 X = 0; X < W; ++X)
		{
			Colors.Add(FColor(uint8((X * 37 + Y * 11) & 255), uint8((X * 5 + Y * 71) & 255), uint8((X * 13 + Y * 3) & 255), uint8((X * 29 + Y * 17) & 255)));
		}
		return Colors;
	}

	bool Within(int32 Got, int32 Want, int32 Tolerance) { return FMath::Abs(Got - Want) <= Tolerance; }
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSpoutSendOptionsPlan, "SpoutPlugin.SendOptions.PlanForEachSource", SPOUT_OPTIONS_FLAGS)
bool FSpoutSendOptionsPlan::RunTest(const FString&)
{
	using namespace SpoutSendConversion;
	using SpoutSendConvert::EColorOp;
	using SpoutSendConvert::EAlphaOp;
	const FIntPoint HD(1920, 1080);
	const FSpoutSendOptions Defaults;
	TestFalse(TEXT("defaults never convert a render target"), MayConvert(Defaults, ESource::RenderTarget));
	TestFalse(TEXT("defaults never convert a viewport"), MayConvert(Defaults, ESource::Viewport));
	for (EPixelFormat Format : { PF_B8G8R8A8, PF_R8G8B8A8, PF_A2B10G10R10, PF_FloatRGBA })
	{
		for (bool bSrgb : { false, true })
		{
			TestFalse(FString::Printf(TEXT("defaults: no pass for %s%s"), GetPixelFormatString(Format), bSrgb ? TEXT(" sRGB") : TEXT("")),
				Resolve(Defaults, ESource::RenderTarget, Format, bSrgb, HD).bConvert);
		}
	}

	FSpoutSendOptions AutoAlpha;
	AutoAlpha.Alpha = ESpoutSendAlpha::Auto;
	TestFalse(TEXT("Alpha Auto leaves a render target alone"), MayConvert(AutoAlpha, ESource::RenderTarget));
	const FPlan ViewportAuto = Resolve(AutoAlpha, ESource::Viewport, PF_A2B10G10R10, false, HD);
	TestTrue(TEXT("Alpha Auto makes a viewport opaque"), ViewportAuto.bConvert && ViewportAuto.Params.AlphaOp == EAlphaOp::Opaque
		&& ViewportAuto.Params.ColorOp == EColorOp::None && ViewportAuto.OutputFormat == PF_A2B10G10R10);
	const FPlan SceneColorAuto = Resolve(AutoAlpha, ESource::SceneColor, PF_FloatRGBA, false, HD);
	TestTrue(TEXT("Alpha Auto makes scene colour opaque and keeps it linear"), SceneColorAuto.bConvert
		&& SceneColorAuto.Params.AlphaOp == EAlphaOp::Opaque && SceneColorAuto.Params.ColorOp == EColorOp::None
		&& SceneColorAuto.OutputFormat == PF_FloatRGBA);

	FSpoutSendOptions Eight;
	Eight.PublishAs = ESpoutSendFormat::Bgra8;
	const FPlan FloatTo8 = Resolve(Eight, ESource::RenderTarget, PF_FloatRGBA, false, HD);
	TestTrue(TEXT("16-bit float to 8-bit encodes to sRGB"), FloatTo8.bConvert && FloatTo8.OutputFormat == PF_B8G8R8A8 && FloatTo8.Params.ColorOp == EColorOp::LinearToSrgb);
	const FPlan ViewportTo8 = Resolve(Eight, ESource::Viewport, PF_A2B10G10R10, false, HD);
	TestTrue(TEXT("a 10-bit viewport to 8-bit keeps its display values"), ViewportTo8.bConvert && ViewportTo8.Params.ColorOp == EColorOp::None);
	TestTrue(TEXT("16-bit float scene colour to 8-bit encodes to sRGB"),
		Resolve(Eight, ESource::SceneColor, PF_FloatRGBA, false, HD).Params.ColorOp == EColorOp::LinearToSrgb);
	const FPlan Srgb8To8 = Resolve(Eight, ESource::RenderTarget, PF_B8G8R8A8, true, HD);
	TestFalse(TEXT("an 8-bit sRGB BGRA render target is already what 8-bit asks for"), Srgb8To8.bConvert);
	const FPlan Linear8To8 = Resolve(Eight, ESource::RenderTarget, PF_B8G8R8A8, false, HD);
	TestTrue(TEXT("an 8-bit linear render target is encoded to sRGB"), Linear8To8.bConvert && Linear8To8.Params.ColorOp == EColorOp::LinearToSrgb);
	const FPlan Rgba8To8 = Resolve(Eight, ESource::RenderTarget, PF_R8G8B8A8, true, HD);
	TestTrue(TEXT("an RGBA8 sRGB render target is swizzled, re-encoded from its sRGB view"), Rgba8To8.bConvert && Rgba8To8.Params.ColorOp == EColorOp::LinearToSrgb);

	FSpoutSendOptions Float;
	Float.PublishAs = ESpoutSendFormat::Rgba16Float;
	TestTrue(TEXT("a viewport to 16-bit float is decoded to linear"), Resolve(Float, ESource::Viewport, PF_A2B10G10R10, false, HD).Params.ColorOp == EColorOp::SrgbToLinear);
	const FPlan Srgb8ToFloat = Resolve(Float, ESource::RenderTarget, PF_B8G8R8A8, true, HD);
	TestTrue(TEXT("an 8-bit sRGB render target to 16-bit float is linear through its sRGB view"), Srgb8ToFloat.bConvert && Srgb8ToFloat.Params.ColorOp == EColorOp::None);
	TestFalse(TEXT("16-bit float to 16-bit float with Auto colour changes nothing"), Resolve(Float, ESource::RenderTarget, PF_FloatRGBA, false, HD).bConvert);
	const FPlan SceneColorToFloat = Resolve(Float, ESource::SceneColor, PF_FloatRGBA, false, HD);
	TestTrue(TEXT("16-bit float scene colour to 16-bit float is not decoded again"), SceneColorToFloat.Params.ColorOp == EColorOp::None);

	FSpoutSendOptions MatchViewport;
	MatchViewport.Color = ESpoutSendColor::SRGB;
	TestTrue(TEXT("sRGB on a 16-bit float render target keeps the format and encodes"), Resolve(MatchViewport, ESource::RenderTarget, PF_FloatRGBA, false, HD).Params.ColorOp == EColorOp::LinearToSrgb);
	TestFalse(TEXT("sRGB on a viewport changes nothing"), Resolve(MatchViewport, ESource::Viewport, PF_A2B10G10R10, false, HD).bConvert);
	FSpoutSendOptions Linear;
	Linear.Color = ESpoutSendColor::Linear;
	TestFalse(TEXT("Linear on a 10-bit render target changes nothing"), Resolve(Linear, ESource::RenderTarget, PF_A2B10G10R10, false, HD).bConvert);

	FSpoutSendOptions Half;
	Half.Size = ESpoutSendSize::Percentage;
	Half.SizePercentage = 50.0f;
	TestTrue(TEXT("50% of 1920x1080"), ResolveOutputSize(Half, HD) == FIntPoint(960, 540));
	Half.SizePercentage = 0.0f;
	TestTrue(TEXT("the percentage is clamped to 1%"), ResolveOutputSize(Half, HD) == FIntPoint(19, 11));
	FSpoutSendOptions Fixed;
	Fixed.Size = ESpoutSendSize::Fixed;
	Fixed.FixedSize = FIntPoint(0, 720);
	TestTrue(TEXT("a fixed size is at least 1 pixel"), ResolveOutputSize(Fixed, HD) == FIntPoint(1, 720));
	FSpoutSendOptions Flip;
	Flip.bFlipVertically = true;
	TestTrue(TEXT("a flip alone converts"), Resolve(Flip, ESource::RenderTarget, PF_B8G8R8A8, false, HD).bConvert);

	TestTrue(TEXT("camera height from a 16:9 camera"), SpoutCameraCapture::ResolveSize(FIntPoint(1280, 1), true, 16.0f / 9.0f) == FIntPoint(1280, 720));
	TestTrue(TEXT("camera size as set without matching"), SpoutCameraCapture::ResolveSize(FIntPoint(640, 480), false, 2.39f) == FIntPoint(640, 480));
	const FSpoutSendOptions Camera = SpoutCameraCapture::ResolveOptions(AutoAlpha);
	TestTrue(TEXT("a camera's Same As Source is 8-bit and its Auto alpha opaque"), Camera.PublishAs == ESpoutSendFormat::Bgra8 && Camera.Alpha == ESpoutSendAlpha::Opaque);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSpoutSendOptionsPacer, "SpoutPlugin.SendOptions.FrameRateCapSpacing", SPOUT_OPTIONS_FLAGS)
bool FSpoutSendOptionsPacer::RunTest(const FString&)
{
	// Frames sent in ten simulated seconds of a game running at GameRate under a cap. Jitter moves each frame's time by
	// up to that fraction of an interval around its nominal time, as frame times do around a display's refresh.
	auto Count = [](double GameRate, float Cap, double Jitter)
	{
		FSpoutFramePacer Pacer;
		int32 Sent = 0;
		FRandomStream Random(7);
		for (int32 Frame = 0; Frame < int32(10.0 * GameRate); ++Frame)
		{
			const double T = (Frame + Jitter * Random.FRandRange(-1.0f, 1.0f)) / GameRate;
			Sent += Pacer.TakeFrame(T, Cap) ? 1 : 0;
		}
		return Sent;
	};
	TestTrue(TEXT("60 fps game, cap 30: 30 frames a second"), FMath::Abs(Count(60.0, 30.0f, 0.0) - 300) <= 2);
	TestTrue(TEXT("60 fps game with 10% jitter, cap 30"), FMath::Abs(Count(60.0, 30.0f, 0.1) - 300) <= 3);
	TestTrue(TEXT("144 fps game, cap 60: 60 frames a second"), FMath::Abs(Count(144.0, 60.0f, 0.0) - 600) <= 2);
	TestTrue(TEXT("60 fps game, cap 60 with 15% jitter: no frame dropped"), Count(60.0, 60.0f, 0.15) == 600);
	TestTrue(TEXT("30 fps game, cap 60: every frame"), FMath::Abs(Count(30.0, 60.0f, 0.0) - 300) <= 1);
	TestTrue(TEXT("no cap: every frame"), FMath::Abs(Count(60.0, 0.0f, 0.0) - 600) <= 1);
	FSpoutFramePacer Pacer;
	TestTrue(TEXT("the first frame is due"), Pacer.IsDue(100.0, 10.0f) && Pacer.TakeFrame(100.0, 10.0f));
	TestFalse(TEXT("the next is not due at once"), Pacer.IsDue(100.01, 10.0f));
	TestTrue(TEXT("but is a tenth of a second later"), Pacer.IsDue(100.1, 10.0f));
	TestTrue(TEXT("after a stall the next frame is due, and only one"), Pacer.TakeFrame(105.0, 10.0f) && !Pacer.IsDue(105.01, 10.0f));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSpoutSendOptionsDefaults, "SpoutPlugin.SendOptions.DefaultsPublishTheSourceAsItIs", SPOUT_OPTIONS_FLAGS)
bool FSpoutSendOptionsDefaults::RunTest(const FString&)
{
	using namespace SpoutSendOptionsTests;
	const FName Name = SpoutSendOptionsTests::UniqueName(TEXT("Defaults"));
	TStrongObjectPtr<UTextureRenderTarget2D> Source(NewTarget(32, 16, PF_B8G8R8A8, true));
	const TArray<FColor> Colors = Pattern(32, 16);
	Upload(Source.Get(), Pack8(Colors, PF_B8G8R8A8), 4);
	TestTrue(TEXT("send accepted"), SendWith(Name, Source.Get(), FSpoutSendOptions()));
	const TSharedPtr<FSpoutSharedSender> Sender = FSpoutSenderRegistry::Get().Find(Name, ESpoutType::Sender);
	TestTrue(TEXT("published as the source, BGRA8"), Sender && Sender->SharedFormat == DXGI_FORMAT_B8G8R8A8_UNORM && Sender->Width == 32 && Sender->Height == 16);
	TestTrue(TEXT("with no conversion texture"), Sender && !Sender->SendConvertTexture.IsValid());
	{
		// Options that convert make one; going back to the defaults gives it back.
		FSpoutSendOptions Opaque;
		Opaque.Alpha = ESpoutSendAlpha::Opaque;
		TestTrue(TEXT("send with Alpha Opaque accepted"), SendWith(Name, Source.Get(), Opaque));
		TestTrue(TEXT("a conversion texture exists"), Sender && Sender->SendConvertTexture.IsValid());
		TestTrue(TEXT("send with the defaults again accepted"), SendWith(Name, Source.Get(), FSpoutSendOptions()));
		FlushRenderingCommands();
		TestTrue(TEXT("the conversion texture is released"), Sender && !Sender->SendConvertTexture.IsValid());
	}
	UTexture2D* Texture = Receive(Name);
	const FTexels Got = Read(Texture);
	bool bSame = Got.Bytes.Num() == Colors.Num();
	for (int32 I = 0; bSame && I < Colors.Num(); ++I) bSame = Got.Bytes[I] == Colors[I];
	TestTrue(TEXT("every texel unchanged, alpha included"), bSame);
	CloseBoth(Name, Texture);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSpoutSendOptionsAlpha, "SpoutPlugin.SendOptions.AlphaOpaqueInvertPremultiply", SPOUT_OPTIONS_FLAGS)
bool FSpoutSendOptionsAlpha::RunTest(const FString&)
{
	using namespace SpoutSendOptionsTests;
	TStrongObjectPtr<UTextureRenderTarget2D> Source(NewTarget(32, 16, PF_R8G8B8A8, true));
	const TArray<FColor> Colors = Pattern(32, 16);
	Upload(Source.Get(), Pack8(Colors, PF_R8G8B8A8), 4);
	for (ESpoutSendAlpha Alpha : { ESpoutSendAlpha::Opaque, ESpoutSendAlpha::Invert, ESpoutSendAlpha::Premultiply })
	{
		const FString What = UEnum::GetValueAsString(Alpha);
		const FName Name = SpoutSendOptionsTests::UniqueName(TEXT("Alpha"));
		FSpoutSendOptions Options;
		Options.Alpha = Alpha;
		TestTrue(What + TEXT(": send accepted"), SendWith(Name, Source.Get(), Options));
		const TSharedPtr<FSpoutSharedSender> Sender = FSpoutSenderRegistry::Get().Find(Name, ESpoutType::Sender);
		TestTrue(What + TEXT(": the source's format is kept"), Sender && Sender->SharedFormat == DXGI_FORMAT_R8G8B8A8_UNORM);
		UTexture2D* Texture = Receive(Name);
		const FTexels Got = Read(Texture);
		int32 Misses = Got.Bytes.Num() == Colors.Num() ? 0 : 1;
		FString First;
		for (int32 I = 0; I < Got.Bytes.Num() && I < Colors.Num(); ++I)
		{
			const FColor& S = Colors[I];
			const FColor& G = Got.Bytes[I];
			bool bOk = false;
			if (Alpha == ESpoutSendAlpha::Opaque) bOk = G.R == S.R && G.G == S.G && G.B == S.B && G.A == 255;
			else if (Alpha == ESpoutSendAlpha::Invert) bOk = G.R == S.R && G.G == S.G && G.B == S.B && Within(G.A, 255 - S.A, 1);
			else
			{
				auto Pre = [&S](uint8 C) { return static_cast<int32>(FMath::RoundToInt(C * (S.A / 255.0))); };
				bOk = Within(G.R, Pre(S.R), 1) && Within(G.G, Pre(S.G), 1) && Within(G.B, Pre(S.B), 1) && G.A == S.A;
			}
			if (!bOk && Misses++ == 0) First = FString::Printf(TEXT(" (texel %d: sent %s, got %s)"), I, *S.ToString(), *G.ToString());
		}
		TestEqual(What + TEXT(": every texel") + First, Misses, 0);
		CloseBoth(Name, Texture);
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSpoutSendOptionsColor, "SpoutPlugin.SendOptions.FormatAndColorValues", SPOUT_OPTIONS_FLAGS)
bool FSpoutSendOptionsColor::RunTest(const FString&)
{
	using namespace SpoutSendOptionsTests;
	// 16-bit float linear values published as 8-bit: the exact sRGB encode, clamped to 0-1.
	{
		const TArray<float> Values = { 0.0f, 0.001f, 0.0031308f, 0.01f, 0.05f, 0.1f, 0.2140f, 0.5f, 0.8f, 1.0f, 1.5f, -0.1f, 0.25f, 0.75f, 0.9f, 0.002f };
		const int32 W = Values.Num(), H = 2;
		TStrongObjectPtr<UTextureRenderTarget2D> Source(NewTarget(W, H, PF_FloatRGBA, true));
		TArray<uint8> Bytes;
		Bytes.SetNumZeroed(W * H * sizeof(FFloat16Color));
		FFloat16Color* Texels = reinterpret_cast<FFloat16Color*>(Bytes.GetData());
		for (int32 Y = 0; Y < H; ++Y)
		for (int32 X = 0; X < W; ++X)
		{
			const float V = Values[X];
			Texels[Y * W + X] = FFloat16Color(FLinearColor(V, Values[(X + 5) % W], Values[(X + 9) % W], 0.5f));
		}
		Upload(Source.Get(), Bytes, sizeof(FFloat16Color));
		const FName Name = SpoutSendOptionsTests::UniqueName(TEXT("FloatTo8"));
		FSpoutSendOptions Options;
		Options.PublishAs = ESpoutSendFormat::Bgra8;
		TestTrue(TEXT("16-bit float to 8-bit: send accepted"), SendWith(Name, Source.Get(), Options));
		const TSharedPtr<FSpoutSharedSender> Sender = FSpoutSenderRegistry::Get().Find(Name, ESpoutType::Sender);
		TestTrue(TEXT("published as BGRA8"), Sender && Sender->SharedFormat == DXGI_FORMAT_B8G8R8A8_UNORM);
		UTexture2D* Texture = Receive(Name);
		const FTexels Got = Read(Texture);
		int32 Misses = Got.Bytes.Num() == W * H ? 0 : 1;
		FString First;
		for (int32 I = 0; I < Got.Bytes.Num(); ++I)
		{
			const int32 X = I % W;
			auto Want = [](float V) { return static_cast<int32>(FMath::RoundToInt(255.0 * Encode(FFloat16(V).GetFloat()))); };
			const FColor& G = Got.Bytes[I];
			const bool bOk = Within(G.R, Want(Values[X]), 1) && Within(G.G, Want(Values[(X + 5) % W]), 1) && Within(G.B, Want(Values[(X + 9) % W]), 1) && Within(G.A, 128, 1);
			if (!bOk && Misses++ == 0) First = FString::Printf(TEXT(" (texel %d: value %f gave %s, want R %d)"), I, Values[X], *G.ToString(), Want(Values[X]));
		}
		TestEqual(TEXT("16-bit float to 8-bit: every texel is the sRGB encode") + First, Misses, 0);
		CloseBoth(Name, Texture);
	}

	// Every 8-bit code through an sRGB render target's view and back: an option that converts (alpha opaque) must not
	// change the colour bytes at all.
	{
		const int32 W = 256, H = 1;
		TStrongObjectPtr<UTextureRenderTarget2D> Source(NewTarget(W, H, PF_B8G8R8A8, false));
		TArray<FColor> Colors;
		for (int32 X = 0; X < W; ++X) Colors.Add(FColor(uint8(X), uint8(255 - X), uint8((X * 7) & 255), 0));
		Upload(Source.Get(), Pack8(Colors, PF_B8G8R8A8), 4);
		const FName Name = SpoutSendOptionsTests::UniqueName(TEXT("SrgbRoundTrip"));
		FSpoutSendOptions Options;
		Options.Alpha = ESpoutSendAlpha::Opaque;
		TestTrue(TEXT("sRGB round trip: send accepted"), SendWith(Name, Source.Get(), Options));
		UTexture2D* Texture = Receive(Name);
		const FTexels Got = Read(Texture);
		int32 Misses = Got.Bytes.Num() == W ? 0 : 1;
		FString First;
		for (int32 X = 0; X < Got.Bytes.Num(); ++X)
		{
			const FColor& G = Got.Bytes[X];
			const bool bOk = G.R == Colors[X].R && G.G == Colors[X].G && G.B == Colors[X].B && G.A == 255;
			if (!bOk && Misses++ == 0) First = FString::Printf(TEXT(" (code %d gave %s)"), X, *G.ToString());
		}
		TestEqual(TEXT("sRGB round trip: every code is unchanged") + First, Misses, 0);
		CloseBoth(Name, Texture);
	}

	// 8-bit sRGB values published as 16-bit float: linear values.
	{
		const int32 W = 256, H = 1;
		TStrongObjectPtr<UTextureRenderTarget2D> Source(NewTarget(W, H, PF_B8G8R8A8, false));
		TArray<FColor> Colors;
		for (int32 X = 0; X < W; ++X) Colors.Add(FColor(uint8(X), uint8(X), uint8(X), uint8(X)));
		Upload(Source.Get(), Pack8(Colors, PF_B8G8R8A8), 4);
		const FName Name = SpoutSendOptionsTests::UniqueName(TEXT("SrgbToFloat"));
		FSpoutSendOptions Options;
		Options.PublishAs = ESpoutSendFormat::Rgba16Float;
		TestTrue(TEXT("8-bit sRGB to 16-bit float: send accepted"), SendWith(Name, Source.Get(), Options));
		const TSharedPtr<FSpoutSharedSender> Sender = FSpoutSenderRegistry::Get().Find(Name, ESpoutType::Sender);
		TestTrue(TEXT("published as RGBA16F"), Sender && Sender->SharedFormat == DXGI_FORMAT_R16G16B16A16_FLOAT);
		UTexture2D* Texture = Receive(Name);
		const FTexels Got = Read(Texture);
		int32 Misses = Got.Half.Num() == W ? 0 : 1;
		FString First;
		for (int32 X = 0; X < Got.Half.Num(); ++X)
		{
			const double Want = Decode(X / 255.0);
			const double R = Got.Half[X].R.GetFloat();
			// The source is read through its sRGB view, so this is the sampler's decode, which GPUs approximate: within half an
			// 8-bit step of the exact curve (0.43 at worst on an RTX 5080), the same decode a material sampling the target gets.
			const double Step = Decode(FMath::Min(X + 1, 255) / 255.0) - Decode(X / 255.0);
			const bool bOk = FMath::Abs(R - Want) <= FMath::Max(1e-3, Step / 2.0) && FMath::Abs(Got.Half[X].A.GetFloat() - X / 255.0) <= 2e-3;
			if (!bOk && Misses++ == 0) First = FString::Printf(TEXT(" (code %d gave %f, want %f)"), X, R, Want);
		}
		TestEqual(TEXT("8-bit sRGB to 16-bit float: every code is the sRGB decode, within half a step") + First, Misses, 0);
		CloseBoth(Name, Texture);
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSpoutSendOptionsSize, "SpoutPlugin.SendOptions.SizeAndFlip", SPOUT_OPTIONS_FLAGS)
bool FSpoutSendOptionsSize::RunTest(const FString&)
{
	using namespace SpoutSendOptionsTests;
	const int32 W = 64, H = 32;
	TStrongObjectPtr<UTextureRenderTarget2D> Source(NewTarget(W, H, PF_B8G8R8A8, true));
	const TArray<FColor> Colors = Pattern(W, H);
	Upload(Source.Get(), Pack8(Colors, PF_B8G8R8A8), 4);

	// Flip: row Y of the published frame is row H - 1 - Y of the source, exactly.
	{
		const FName Name = SpoutSendOptionsTests::UniqueName(TEXT("Flip"));
		FSpoutSendOptions Options;
		Options.bFlipVertically = true;
		TestTrue(TEXT("flip: send accepted"), SendWith(Name, Source.Get(), Options));
		UTexture2D* Texture = Receive(Name);
		const FTexels Got = Read(Texture);
		int32 Misses = Got.Bytes.Num() == W * H ? 0 : 1;
		for (int32 Y = 0; Y < Got.H && Misses == 0; ++Y)
		for (int32 X = 0; X < Got.W; ++X)
		{
			if (Got.Bytes[Y * W + X] != Colors[(H - 1 - Y) * W + X]) { ++Misses; break; }
		}
		TestEqual(TEXT("flip: every row comes from the mirrored row"), Misses, 0);
		CloseBoth(Name, Texture);
	}

	// A reduction to half: each pixel is the average of its 2x2 block.
	{
		const FName Name = SpoutSendOptionsTests::UniqueName(TEXT("Half"));
		FSpoutSendOptions Options;
		Options.Size = ESpoutSendSize::Percentage;
		Options.SizePercentage = 50.0f;
		TestTrue(TEXT("50%: send accepted"), SendWith(Name, Source.Get(), Options));
		const TSharedPtr<FSpoutSharedSender> Sender = FSpoutSenderRegistry::Get().Find(Name, ESpoutType::Sender);
		TestTrue(TEXT("50%: published at 32x16"), Sender && Sender->Width == 32 && Sender->Height == 16);
		UTexture2D* Texture = Receive(Name);
		const FTexels Got = Read(Texture);
		int32 Misses = Got.Bytes.Num() == 32 * 16 ? 0 : 1;
		FString First;
		for (int32 Y = 0; Y < Got.H && Got.Bytes.Num() == 32 * 16; ++Y)
		for (int32 X = 0; X < Got.W; ++X)
		{
			// Channel 0 to 3: R, G, B, A.
			auto Average = [&](int32 Channel)
			{
				int32 Sum = 0;
				for (int32 DY = 0; DY < 2; ++DY) for (int32 DX = 0; DX < 2; ++DX)
				{
					const FColor& C = Colors[(Y * 2 + DY) * W + X * 2 + DX];
					Sum += Channel == 0 ? C.R : Channel == 1 ? C.G : Channel == 2 ? C.B : C.A;
				}
				return static_cast<int32>(FMath::RoundToInt(Sum / 4.0));
			};
			const FColor& G = Got.Bytes[Y * 32 + X];
			const bool bOk = Within(G.R, Average(0), 1) && Within(G.G, Average(1), 1) && Within(G.B, Average(2), 1) && Within(G.A, Average(3), 1);
			if (!bOk && Misses++ == 0) First = FString::Printf(TEXT(" (pixel %d,%d gave %s)"), X, Y, *G.ToString());
		}
		TestEqual(TEXT("50%: every pixel is its block's average") + First, Misses, 0);
		CloseBoth(Name, Texture);
	}

	// Fixed and enlarged sizes are published at that size.
	for (const FIntPoint& Size : { FIntPoint(100, 30), FIntPoint(128, 64) })
	{
		const FName Name = SpoutSendOptionsTests::UniqueName(TEXT("Fixed"));
		FSpoutSendOptions Options;
		Options.Size = ESpoutSendSize::Fixed;
		Options.FixedSize = Size;
		TestTrue(TEXT("fixed size: send accepted"), SendWith(Name, Source.Get(), Options));
		const TSharedPtr<FSpoutSharedSender> Sender = FSpoutSenderRegistry::Get().Find(Name, ESpoutType::Sender);
		TestTrue(FString::Printf(TEXT("published at %dx%d"), Size.X, Size.Y), Sender && Sender->Width == uint32(Size.X) && Sender->Height == uint32(Size.Y));
		USpoutBPFunctionLibrary::CloseSender(Name);
		FlushRenderingCommands();
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSpoutSendOptionsCap, "SpoutPlugin.SendOptions.FrameRateCapSkipsFrames", SPOUT_OPTIONS_FLAGS)
bool FSpoutSendOptionsCap::RunTest(const FString&)
{
	using namespace SpoutSendOptionsTests;
	const FName Name = SpoutSendOptionsTests::UniqueName(TEXT("Cap"));
	TStrongObjectPtr<UTextureRenderTarget2D> Source(NewTarget(16, 16, PF_B8G8R8A8, true));
	FSpoutSendOptions Options;
	Options.MaxFrameRate = 4.0f;
	TestTrue(TEXT("the first frame is sent"), SendWith(Name, Source.Get(), Options));
	const int64 First = USpoutBPFunctionLibrary::GetSpoutStreamStatus(Name, ESpoutType::Sender).FramesSubmitted;
	TestTrue(TEXT("a frame right after it is accepted"), SendWith(Name, Source.Get(), Options));
	TestFalse(TEXT("and the next is not due yet"), FSpoutSender::IsFrameDue(Name, Options.MaxFrameRate));
	TestEqual(TEXT("but publishes nothing"), USpoutBPFunctionLibrary::GetSpoutStreamStatus(Name, ESpoutType::Sender).FramesSubmitted, First);
	FPlatformProcess::Sleep(0.3f);
	TestTrue(TEXT("a quarter of a second later the next frame is due"), FSpoutSender::IsFrameDue(Name, Options.MaxFrameRate));
	TestTrue(TEXT("and sent"), SendWith(Name, Source.Get(), Options));
	TestTrue(TEXT("and published"), USpoutBPFunctionLibrary::GetSpoutStreamStatus(Name, ESpoutType::Sender).FramesSubmitted > First);
	USpoutBPFunctionLibrary::CloseSender(Name);
	FlushRenderingCommands();

	// A source the plugin refuses is refused on every call, also on the frames the cap would skip.
	const FName Refused = SpoutSendOptionsTests::UniqueName(TEXT("CapRefused"));
	// G16: a render-target format on every supported engine (UE 5.3 asserts on R32 float targets), and not one Spout shares.
	TStrongObjectPtr<UTextureRenderTarget2D> Unsupported(NewTarget(16, 16, PF_G16, true));
	// The refusal is logged at most once every 5 s for all callers, so it may not appear here: tolerated, not required.
	// UE 5.6 added the optional expectation (-1). Earlier engines reject it, and a warning nobody expected only marks the
	// test as passed with warnings there.
#if !UE_VERSION_OLDER_THAN(5, 6, 0)
	AddExpectedMessage(TEXT("which this plugin cannot share"), ELogVerbosity::Warning, EAutomationExpectedMessageFlags::Contains, -1);
#endif
	TestFalse(TEXT("an unsupported render target is refused"), SendWith(Refused, Unsupported.Get(), Options));
	TestFalse(TEXT("and refused again at once"), SendWith(Refused, Unsupported.Get(), Options));
	USpoutBPFunctionLibrary::CloseSender(Refused);
	FlushRenderingCommands();
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSpoutSendFrameDataAndSync, "SpoutPlugin.SendOptions.FrameDataAndFrameSyncTravelWithFrames", SPOUT_OPTIONS_FLAGS)
bool FSpoutSendFrameDataAndSync::RunTest(const FString&)
{
	using namespace SpoutSendOptionsTests;
	const FName Name = SpoutSendOptionsTests::UniqueName(TEXT("Data"));
	const FTCHARToUTF8 Utf8(*Name.ToString());
	TStrongObjectPtr<UTextureRenderTarget2D> Source(NewTarget(16, 16, PF_B8G8R8A8, true));
	FString Text;

	TestTrue(TEXT("frame data is set"), USpoutBPFunctionLibrary::SetSpoutFrameData(Name, TEXT("{\"frame\":1}")));
	FSpoutSendOptions Options;
	Options.bSignalFrameSync = true;
	TestTrue(TEXT("a frame is sent"), SendWith(Name, Source.Get(), Options));
	TestTrue(TEXT("the receiving side reads the frame data"), USpoutBPFunctionLibrary::GetSpoutFrameData(Name, Text));
	TestEqual(TEXT("as it was set"), Text, FString(TEXT("{\"frame\":1}")));

	FSpoutSyncEventWaiter Waiter;
	if (TestTrue(TEXT("the sender created its frame sync event"), Waiter.TryOpen(Utf8.Get())))
	{
		Waiter.Wait(0);
		USpoutBPFunctionLibrary::SetSpoutFrameData(Name, TEXT("{\"frame\":2}"));
		TestTrue(TEXT("the next frame is sent"), SendWith(Name, Source.Get(), Options));
		TestTrue(TEXT("and signals frame sync"), Waiter.Wait(1000));
		USpoutBPFunctionLibrary::GetSpoutFrameData(Name, Text);
		TestEqual(TEXT("with its own frame data"), Text, FString(TEXT("{\"frame\":2}")));

		Options.bSignalFrameSync = false;
		TestTrue(TEXT("a frame without the option is sent"), SendWith(Name, Source.Get(), Options));
		TestFalse(TEXT("and does not signal"), Waiter.Wait(0));
		Waiter.Close();
	}

	AddExpectedMessage(TEXT("longer than its buffer"), ELogVerbosity::Warning, EAutomationExpectedMessageFlags::Contains, 1);
	TestFalse(TEXT("a text longer than its buffer is refused"), USpoutBPFunctionLibrary::SetSpoutFrameData(Name, FString::ChrN(100, TEXT('a')), 64));

	USpoutBPFunctionLibrary::CloseSender(Name);
	FlushRenderingCommands();
	// The receiving side re-checks the sender at most twice a second.
	FPlatformProcess::Sleep(0.6f);
	TestFalse(TEXT("a closed sender has no frame data"), USpoutBPFunctionLibrary::GetSpoutFrameData(Name, Text));
	TestTrue(TEXT("and gives an empty text"), Text.IsEmpty());
	TestFalse(TEXT("and no frame sync event"), Waiter.TryOpen(Utf8.Get()));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSpoutReceiveAlpha, "SpoutPlugin.SendOptions.ReceiveAlphaIgnoreInvertAndSessionRule", SPOUT_OPTIONS_FLAGS)
bool FSpoutReceiveAlpha::RunTest(const FString&)
{
	using namespace SpoutSendOptionsTests;
	AddExpectedMessage(TEXT("refused a receive asking for Alpha"), ELogVerbosity::Warning, EAutomationExpectedMessageFlags::Contains, 0);
	const int32 W = 32, H = 8;
	TStrongObjectPtr<UTextureRenderTarget2D> Source(NewTarget(W, H, PF_B8G8R8A8, true));
	const TArray<FColor> Colors = Pattern(W, H);
	Upload(Source.Get(), Pack8(Colors, PF_B8G8R8A8), 4);
	const FName Name = SpoutSendOptionsTests::UniqueName(TEXT("ReceiveAlpha"));
	TestTrue(TEXT("send accepted"), SendWith(Name, Source.Get(), FSpoutSendOptions()));
	for (ESpoutReceiveAlpha Alpha : { ESpoutReceiveAlpha::Ignore, ESpoutReceiveAlpha::Invert })
	{
		const FString What = UEnum::GetValueAsString(Alpha);
		TStrongObjectPtr<UTextureRenderTarget2D> Output(NewTarget(W, H, PF_B8G8R8A8, true));
		UTexture2D* Texture = Receive(Name, Alpha, Output.Get());
		if (!TestNotNull(What + TEXT(": receive accepted"), Texture)) continue;
		TestTrue(What + TEXT(": the session reports it"), USpoutBPFunctionLibrary::GetSpoutReceiverSessionInfo(Name).Alpha == Alpha);
		for (UTexture* Read8 : { static_cast<UTexture*>(Texture), static_cast<UTexture*>(Output.Get()) })
		{
			const FTexels Got = Read(Read8);
			int32 Misses = Got.Bytes.Num() == W * H ? 0 : 1;
			for (int32 I = 0; I < Got.Bytes.Num() && I < Colors.Num(); ++I)
			{
				const FColor& G = Got.Bytes[I];
				const int32 WantA = Alpha == ESpoutReceiveAlpha::Ignore ? 255 : 255 - Colors[I].A;
				if (G.R != Colors[I].R || G.G != Colors[I].G || G.B != Colors[I].B || !Within(G.A, WantA, 1)) ++Misses;
			}
			TestEqual(What + (Read8 == Texture ? TEXT(": the received texture") : TEXT(": the output render target")), Misses, 0);
		}
		// Another Alpha for the same session is refused until Close Receiver.
		UTexture2D* Other = Receive(Name, ESpoutReceiveAlpha::Use);
		TestNull(What + TEXT(": a receive asking for Use is refused"), Other);
		TestTrue(What + TEXT(": as Alpha Conflict"), USpoutBPFunctionLibrary::GetSpoutReceiverSessionInfo(Name).LastResult == ESpoutReceiveResult::AlphaConflict);
		UMaterialInstanceDynamic* NoMaterial = nullptr;
		USpoutBPFunctionLibrary::CloseReceiver(Name, Texture, NoMaterial);
		FlushRenderingCommands();
	}
	USpoutBPFunctionLibrary::CloseSender(Name);
	FlushRenderingCommands();
	return true;
}

#if WITH_EDITOR
namespace SpoutSendOptionsTests
{
	struct FScopedEditorWorld
	{
		UWorld* World;
		ESpoutStartupPolicy Before;
		FScopedEditorWorld() : World(UWorld::CreateWorld(EWorldType::Editor, false)), Before(GetDefault<USpoutSettings>()->StartupPolicy)
		{
			GetMutableDefault<USpoutSettings>()->StartupPolicy = ESpoutStartupPolicy::EditorAndPlay;
		}
		~FScopedEditorWorld()
		{
			GetMutableDefault<USpoutSettings>()->StartupPolicy = Before;
			if (World) World->DestroyWorld(false);
			FlushRenderingCommands();
		}
	};
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSpoutCameraSenders, "SpoutPlugin.SendOptions.CameraComponentAndActorSend", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FSpoutCameraSenders::RunTest(const FString&)
{
	using namespace SpoutSendOptionsTests;
	AddExpectedMessage(TEXT("World has no context"), ELogVerbosity::Warning, EAutomationExpectedMessageFlags::Contains, 0);
	AddExpectedMessage(TEXT("no Camera is set"), ELogVerbosity::Warning, EAutomationExpectedMessageFlags::Contains, 0);
	FScopedEditorWorld Editor;
	if (!TestNotNull(TEXT("editor world"), Editor.World)) return false;
	ACameraActor* CameraActor = Editor.World->SpawnActor<ACameraActor>();
	if (!TestNotNull(TEXT("camera placed"), CameraActor)) return false;
	CameraActor->GetCameraComponent()->SetAspectRatio(2.0f);
	// Away from the origin, so the published camera data is checked against values that are not defaults.
	CameraActor->SetActorLocationAndRotation(FVector(120.0, -340.0, 560.0), FRotator(-15.0, 30.0, 0.0));

	// The component on the camera: 400 wide at the camera's 2:1, 8-bit.
	{
		USpoutCameraSenderComponent* Component = NewObject<USpoutCameraSenderComponent>(CameraActor);
		const FName Name = SpoutSendOptionsTests::UniqueName(TEXT("CameraComponent"));
		Component->SpoutName = Name;
		Component->Resolution = FIntPoint(400, 300);
		Component->bSendInEditor = true;
		Component->bPublishCameraData = true;
		Component->RegisterComponent();
		for (int32 Tick = 0; Tick < 3; ++Tick)
		{
			Component->TickComponent(1.f / 60.f, LEVELTICK_All, nullptr);
			FlushRenderingCommands();
		}
		const TSharedPtr<FSpoutSharedSender> Sender = FSpoutSenderRegistry::Get().Find(Name, ESpoutType::Sender);
		TestTrue(TEXT("component: published at 400x200 (the camera's aspect ratio)"), Sender && Sender->Width == 400 && Sender->Height == 200);
		TestTrue(TEXT("component: as 8-bit"), Sender && Sender->SharedFormat == DXGI_FORMAT_B8G8R8A8_UNORM);
		TestTrue(TEXT("component: its render target is 16-bit float"), Component->GetCameraRenderTarget() && Component->GetCameraRenderTarget()->GetFormat() == PF_FloatRGBA);
		TestTrue(TEXT("component: Status says it sends ") + Component->Status, Component->Status.StartsWith(TEXT("Sending")));

		// Publish Camera Data: the receiving side reads the view each frame was rendered with.
		{
			const UCameraComponent* Lens = CameraActor->GetCameraComponent();
			FSpoutCameraData CameraData;
			TestTrue(TEXT("camera data: the receiving side reads it"), USpoutBPFunctionLibrary::GetSpoutCameraData(Name, CameraData));
			TestTrue(TEXT("camera data: the rendered size, 400x200"), CameraData.Width == 400 && CameraData.Height == 200);
			TestTrue(TEXT("camera data: the camera's field of view"), FMath::IsNearlyEqual(CameraData.FieldOfView, Lens->FieldOfView, 0.001f));
			TestTrue(TEXT("camera data: the camera's location"), CameraData.Location.Equals(Lens->GetComponentLocation(), 0.01));
			TestTrue(TEXT("camera data: the camera's rotation"), CameraData.Rotation.Equals(Lens->GetComponentRotation(), 0.001));
			TestTrue(TEXT("camera data: perspective, stamped with a frame number"), !CameraData.bOrthographic && CameraData.Frame > 0);

			// Turning the option off clears the record with the next frame, so it never describes later frames.
			Component->bPublishCameraData = false;
			Component->TickComponent(1.f / 60.f, LEVELTICK_All, nullptr);
			FlushRenderingCommands();
			FString Text;
			USpoutBPFunctionLibrary::GetSpoutFrameData(Name, Text);
			TestTrue(TEXT("camera data off: the frame data is empty"), Text.IsEmpty());
			TestFalse(TEXT("camera data off: no camera data"), USpoutBPFunctionLibrary::GetSpoutCameraData(Name, CameraData));
		}

		// The editor registers a component again on each property edit: the stream goes on.
		const int64 BeforeReregister = USpoutBPFunctionLibrary::GetSpoutStreamStatus(Name, ESpoutType::Sender).FramesSubmitted;
		Component->ReregisterComponent();
		for (int32 Tick = 0; Tick < 2; ++Tick)
		{
			Component->TickComponent(1.f / 60.f, LEVELTICK_All, nullptr);
			FlushRenderingCommands();
		}
		TestTrue(TEXT("re-registered: still sending ") + Component->Status, Component->Status.StartsWith(TEXT("Sending"))
			&& USpoutBPFunctionLibrary::GetSpoutStreamStatus(Name, ESpoutType::Sender).FramesSubmitted > BeforeReregister);

		const int64 Frames = USpoutBPFunctionLibrary::GetSpoutStreamStatus(Name, ESpoutType::Sender).FramesSubmitted;
		Component->SetPaused(true);
		Component->TickComponent(1.f / 60.f, LEVELTICK_All, nullptr);
		FlushRenderingCommands();
		TestTrue(TEXT("paused: Status says so"), Component->Status.StartsWith(TEXT("Paused")));
		TestEqual(TEXT("paused: no frame published"), USpoutBPFunctionLibrary::GetSpoutStreamStatus(Name, ESpoutType::Sender).FramesSubmitted, Frames);
		TestTrue(TEXT("paused: the name stays published"), FSpoutSenderRegistry::Get().Find(Name, ESpoutType::Sender).IsValid());
		Component->DestroyComponent();
		FlushRenderingCommands();
		TestFalse(TEXT("a removed component closes its stream"), USpoutBPFunctionLibrary::GetSpoutStreamStatus(Name, ESpoutType::Sender).bActive);
	}

	// The actor's Camera source, with a fixed size and 16-bit float output.
	{
		ASpoutSenderActor* Actor = Editor.World->SpawnActor<ASpoutSenderActor>();
		if (!TestNotNull(TEXT("sender placed"), Actor)) return false;
		TestTrue(TEXT("a new sender starts with Alpha Auto"), Actor->SendOptions.Alpha == ESpoutSendAlpha::Auto);
		{
			// A spawn template (like a Blueprint subclass's defaults) keeps the Alpha its author chose.
			Actor->SendOptions.Alpha = ESpoutSendAlpha::Invert;
			FActorSpawnParameters FromTemplate;
			FromTemplate.Template = Actor;
			ASpoutSenderActor* Copy = Editor.World->SpawnActor<ASpoutSenderActor>(FromTemplate);
			TestTrue(TEXT("a sender spawned from a template keeps its Alpha"), Copy && Copy->SendOptions.Alpha == ESpoutSendAlpha::Invert);
			if (Copy) Copy->Destroy();
			Actor->SendOptions.Alpha = ESpoutSendAlpha::Auto;
		}
		const FName Name = SpoutSendOptionsTests::UniqueName(TEXT("CameraActor"));
		Actor->SpoutName = Name;
		Actor->bSendInEditor = true;
		Actor->SendFrom = ESpoutSendTextureFrom::Camera;
		Actor->Tick(1.f / 60.f);
		TestTrue(TEXT("without a camera, Status says so"), Actor->Status.Contains(TEXT("no Camera is set")));
		Actor->Camera = CameraActor;
		Actor->CameraResolution = FIntPoint(320, 200);
		Actor->bMatchCameraAspectRatio = false;
		Actor->SendOptions.PublishAs = ESpoutSendFormat::Rgba16Float;
		for (int32 Tick = 0; Tick < 3; ++Tick)
		{
			Actor->Tick(1.f / 60.f);
			FlushRenderingCommands();
		}
		const TSharedPtr<FSpoutSharedSender> Sender = FSpoutSenderRegistry::Get().Find(Name, ESpoutType::Sender);
		TestTrue(TEXT("actor: published at 320x200"), Sender && Sender->Width == 320 && Sender->Height == 200);
		TestTrue(TEXT("actor: as 16-bit float"), Sender && Sender->SharedFormat == DXGI_FORMAT_R16G16B16A16_FLOAT);
		TestTrue(TEXT("actor: Status says it sends ") + Actor->Status, Actor->Status.StartsWith(TEXT("Sending")));
		Actor->Destroy();
		FlushRenderingCommands();
		TestFalse(TEXT("a deleted actor closes its stream"), USpoutBPFunctionLibrary::GetSpoutStreamStatus(Name, ESpoutType::Sender).bActive);
	}
	CameraActor->Destroy();
	return true;
}
#endif

#endif
