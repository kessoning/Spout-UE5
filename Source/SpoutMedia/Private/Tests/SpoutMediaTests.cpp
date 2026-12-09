// Copyright (c) 2026 Giovanni Muzio (Kesson)
// SPDX-License-Identifier: MIT
// Spout plugin for Unreal Engine 5 - https://github.com/kessoning/Spout-UE5
//
// Spout Media Source and Spout Media Output. The player is driven through the Media Framework's player interface, so
// its frames can be compared texel for texel with what a sender published. A Media Player and a Media Texture then
// show a sender through the whole Media Framework path, and a Media Capture of a render target publishes a sender that
// the plugin's own receiver reads back. The names start with SpoutPlugin so the plugin's test filter runs them.
#include "Misc/AutomationTest.h"
#if SPOUT_WITH_TESTS && PLATFORM_WINDOWS
#include "SpoutBPFunctionLibrary.h"
#include "SpoutMediaOutput.h"
#include "SpoutMediaPlayer.h"
#include "SpoutMediaSource.h"
#include "SpoutSendOptions.h"

#include "Engine/Texture2D.h"
#include "Engine/TextureRenderTarget2D.h"
#include "HAL/PlatformTime.h"
#include "IMediaControls.h"
#include "IMediaEventSink.h"
#include "IMediaModule.h"
#include "IMediaPlayer.h"
#include "IMediaPlayerFactory.h"
#include "IMediaSamples.h"
#include "IMediaTextureSample.h"
#include "IMediaTracks.h"
#include "Math/Float16.h"
#include "MediaCapture.h"
#include "MediaPlayer.h"
#include "MediaTexture.h"
#include "Misc/Guid.h"
#include "Modules/ModuleManager.h"
#include "RenderingThread.h"
#include "RHICommandList.h"
#include "TextureResource.h"
#include "UObject/Package.h"
#include "UObject/StrongObjectPtr.h"
#include "UObject/UObjectGlobals.h"

#define SPOUT_MEDIA_FLAGS (EAutomationTestFlags::EditorContext | EAutomationTestFlags::CommandletContext | EAutomationTestFlags::EngineFilter)
// The Media Texture and the Media Capture work at the end of engine frames, so those tests wait across frames.
#define SPOUT_MEDIA_LATENT_FLAGS (EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

namespace SpoutMediaTests
{
	// Not square, so a transposed frame cannot pass.
	constexpr int32 W = 48;
	constexpr int32 H = 32;

	FName UniqueName(const TCHAR* What)
	{
		return FName(*FString::Printf(TEXT("SpoutMediaTest_%s_%s"), What, *FGuid::NewGuid().ToString(EGuidFormats::Digits)));
	}

	/** Many values in every channel and in alpha, for paths that copy texels unchanged. */
	TArray<FColor> VariedPattern()
	{
		TArray<FColor> Colors;
		for (int32 Y = 0; Y < H; ++Y)
		for (int32 X = 0; X < W; ++X)
		{
			Colors.Add(FColor(uint8((X * 37 + Y * 11) & 255), uint8((X * 5 + Y * 71) & 255), uint8((X * 13 + Y * 3) & 255), uint8((X * 29 + Y * 17) & 255)));
		}
		return Colors;
	}

	/**
	 * Only 0 and full scale, which every color path keeps (sRGB or linear; 8-bit, 10-bit or float). Each channel
	 * follows a different rule in X and Y, so a flip, a mirror or a swapped channel does not match.
	 */
	TArray<FColor> ExtremePattern()
	{
		TArray<FColor> Colors;
		for (int32 Y = 0; Y < H; ++Y)
		for (int32 X = 0; X < W; ++X)
		{
			Colors.Add(FColor(
				(X & 1) ? 255 : 0,
				((Y >> 1) & 1) ? 255 : 0,
				(((X / 3) + Y) & 1) ? 255 : 0,
				(X < W / 2 || Y < H / 4) ? 255 : 0));
		}
		return Colors;
	}

	/** Packs colors as raw texels of the given format (rows tightly packed); false for a format not handled here. */
	bool Pack(const TArray<FColor>& Colors, EPixelFormat Format, TArray<uint8>& OutBytes, int32& OutBytesPerTexel)
	{
		OutBytes.Reset();
		switch (Format)
		{
		case PF_B8G8R8A8:
		case PF_R8G8B8A8:
			OutBytesPerTexel = 4;
			for (const FColor& C : Colors)
			{
				const bool bBgra = Format == PF_B8G8R8A8;
				OutBytes.Append({ bBgra ? C.B : C.R, C.G, bBgra ? C.R : C.B, C.A });
			}
			return true;
		case PF_A2B10G10R10:
			OutBytesPerTexel = 4;
			for (const FColor& C : Colors)
			{
				auto Ten = [](uint8 V) { return (uint32(V) * 1023u + 127u) / 255u; };
				const uint32 Packed = Ten(C.R) | (Ten(C.G) << 10) | (Ten(C.B) << 20) | (((uint32(C.A) * 3u + 127u) / 255u) << 30);
				OutBytes.Append(reinterpret_cast<const uint8*>(&Packed), 4);
			}
			return true;
		case PF_FloatRGBA:
			OutBytesPerTexel = 8;
			for (const FColor& C : Colors)
			{
				const FFloat16 Half[4] = { FFloat16(C.R / 255.0f), FFloat16(C.G / 255.0f), FFloat16(C.B / 255.0f), FFloat16(C.A / 255.0f) };
				OutBytes.Append(reinterpret_cast<const uint8*>(Half), sizeof(Half));
			}
			return true;
		default:
			return false;
		}
	}

	UTextureRenderTarget2D* NewTarget(EPixelFormat Format)
	{
		UTextureRenderTarget2D* Target = NewObject<UTextureRenderTarget2D>(GetTransientPackage());
		Target->InitCustomFormat(W, H, Format, /*bForceLinearGamma*/ true);
		Target->UpdateResourceImmediate(true);
		return Target;
	}

	/** Fills a render target with the colors, packed in its format. */
	bool Fill(UTextureRenderTarget2D* Target, const TArray<FColor>& Colors)
	{
		TArray<uint8> Bytes;
		int32 BytesPerTexel = 0;
		if (!Pack(Colors, Target->GetFormat(), Bytes, BytesPerTexel))
		{
			return false;
		}
		FTextureRenderTargetResource* Resource = Target->GameThread_GetRenderTargetResource();
		ENQUEUE_RENDER_COMMAND(SpoutMediaTestUpload)([Resource, Bytes = MoveTemp(Bytes), BytesPerTexel](FRHICommandListImmediate& RHICmdList)
		{
			RHICmdList.UpdateTexture2D(Resource->GetRenderTargetTexture(), 0, FUpdateTextureRegion2D(0, 0, 0, 0, W, H), W * BytesPerTexel, Bytes.GetData());
		});
		FlushRenderingCommands();
		return true;
	}

	/** Reads a texture's texels as 8-bit colors with no gamma change. OutSize is the texture's size (zero without one). */
	void ReadTexels(TFunction<FRHITexture*()> GetTexture_RenderThread, TArray<FColor>& OutColors, FIntPoint& OutSize)
	{
		OutColors.Reset();
		OutSize = FIntPoint::ZeroValue;
		ENQUEUE_RENDER_COMMAND(SpoutMediaTestRead)([GetTexture_RenderThread = MoveTemp(GetTexture_RenderThread), &OutColors, &OutSize](FRHICommandListImmediate& RHICmdList)
		{
			FRHITexture* Texture = GetTexture_RenderThread();
			if (!Texture)
			{
				return;
			}
			OutSize = Texture->GetDesc().Extent;
			RHICmdList.Transition(FRHITransitionInfo(Texture, ERHIAccess::Unknown, ERHIAccess::CopySrc));
			FReadSurfaceDataFlags Flags(RCM_UNorm);
			Flags.SetLinearToGamma(false);
			RHICmdList.ReadSurfaceData(Texture, FIntRect(0, 0, OutSize.X, OutSize.Y), OutColors, Flags);
			RHICmdList.Transition(FRHITransitionInfo(Texture, ERHIAccess::CopySrc, ERHIAccess::SRVMask));
		});
		FlushRenderingCommands();
	}

	void ReadResource(FTextureResource* Resource, TArray<FColor>& OutColors, FIntPoint& OutSize)
	{
		ReadTexels([Resource]() -> FRHITexture* { return Resource ? Resource->GetTextureRHI().GetReference() : nullptr; }, OutColors, OutSize);
	}

	/** The first texel that differs by more than Tolerance, described; empty when every texel matches. */
	FString FirstMismatch(const TArray<FColor>& Got, FIntPoint GotSize, const TArray<FColor>& Want, int32 Tolerance, bool bCompareAlpha)
	{
		if (GotSize != FIntPoint(W, H) || Got.Num() != Want.Num())
		{
			return FString::Printf(TEXT("size %dx%d with %d texels, expected %dx%d"), GotSize.X, GotSize.Y, Got.Num(), W, H);
		}
		for (int32 Index = 0; Index < Want.Num(); ++Index)
		{
			const FColor& G = Got[Index];
			const FColor& E = Want[Index];
			const bool bDiffers = FMath::Abs(G.R - E.R) > Tolerance || FMath::Abs(G.G - E.G) > Tolerance || FMath::Abs(G.B - E.B) > Tolerance
				|| (bCompareAlpha && FMath::Abs(G.A - E.A) > Tolerance);
			if (bDiffers)
			{
				return FString::Printf(TEXT("texel (%d, %d) is %s, expected %s"), Index % W, Index / W, *G.ToString(), *E.ToString());
			}
		}
		return FString();
	}

	bool SenderListed(FName Name)
	{
		TArray<FSpoutSenderInfo> Senders;
		USpoutBPFunctionLibrary::ListSpoutSenders(Senders);
		return Senders.ContainsByPredicate([Name](const FSpoutSenderInfo& Info) { return Info.Name == Name; });
	}

	bool Send(FName Name, UTextureRenderTarget2D* Target)
	{
		const bool bAccepted = USpoutBPFunctionLibrary::SpoutSenderWithOptions(Name, ESpoutSendTextureFrom::TextureRenderTarget2D, Target, FSpoutSendOptions());
		FlushRenderingCommands();
		return bAccepted;
	}

	/** Receives the name synchronously as Linear, so the received texels are the published ones. */
	UTexture2D* Receive(FName Name)
	{
		UTexture2D* Texture = nullptr;
		const bool bAccepted = USpoutBPFunctionLibrary::SpoutReceiverWithMaterial(Name, nullptr, NAME_None, Texture, nullptr, ESpoutColorSpace::Linear, false, ESpoutReceiveAlpha::Use);
		FlushRenderingCommands();
		return bAccepted ? Texture : nullptr;
	}

	void CloseReceiver(FName Name, UTexture2D*& Texture)
	{
		UMaterialInstanceDynamic* NoMaterial = nullptr;
		USpoutBPFunctionLibrary::CloseReceiver(Name, Texture, NoMaterial);
		FlushRenderingCommands();
	}

	IMediaPlayerFactory* SpoutPlayerFactory()
	{
		IMediaModule* MediaModule = FModuleManager::LoadModulePtr<IMediaModule>("Media");
		return MediaModule ? MediaModule->GetPlayerFactory(SpoutMedia::PlayerName) : nullptr;
	}

	class FRecordingSink final : public IMediaEventSink
	{
	public:
		virtual void ReceiveMediaEvent(EMediaEvent Event) override { Events.Add(Event); }
		TArray<EMediaEvent> Events;
	};
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSpoutMediaSourceAndRegistration, "SpoutPlugin.Media.SourceOptionsAndPlayerRegistration", SPOUT_MEDIA_FLAGS)
bool FSpoutMediaSourceAndRegistration::RunTest(const FString& Parameters)
{
	using namespace SpoutMediaTests;

	USpoutMediaSource* Source = NewObject<USpoutMediaSource>(GetTransientPackage());
	TestFalse(TEXT("A source with no sender name is not valid"), Source->Validate());
	Source->SenderName = FName(TEXT("Spout Media Test"));
	TestTrue(TEXT("A source with a sender name is valid"), Source->Validate());
	TestEqual(TEXT("The URL names the sender"), Source->GetUrl(), FString(TEXT("spout://Spout Media Test")));
	TestTrue(TEXT("The source asks for the Spout player"), Source->GetDesiredPlayerName() == SpoutMedia::PlayerName);
	Source->SenderName = FName(*FString::ChrN(300, TEXT('x')));
	TestFalse(TEXT("A name longer than Spout allows is not valid"), Source->Validate());

	Source->ColorSpace = ESpoutColorSpace::Linear;
	Source->Alpha = ESpoutReceiveAlpha::Invert;
	Source->bAsyncReceive = false;
	const IMediaOptions* Options = Source;
	TestTrue(TEXT("Color space is a media option"), Options->HasMediaOption(USpoutMediaSource::ColorSpaceOption));
	TestTrue(TEXT("Alpha is a media option"), Options->HasMediaOption(USpoutMediaSource::AlphaOption));
	TestTrue(TEXT("Async receive is a media option"), Options->HasMediaOption(USpoutMediaSource::AsyncReceiveOption));
	TestEqual(TEXT("Color space option value"), Options->GetMediaOption(USpoutMediaSource::ColorSpaceOption, int64(-1)), int64(ESpoutColorSpace::Linear));
	TestEqual(TEXT("Alpha option value"), Options->GetMediaOption(USpoutMediaSource::AlphaOption, int64(-1)), int64(ESpoutReceiveAlpha::Invert));
	TestFalse(TEXT("Async receive option value"), Options->GetMediaOption(USpoutMediaSource::AsyncReceiveOption, true));

	IMediaPlayerFactory* Factory = SpoutPlayerFactory();
	if (!TestNotNull(TEXT("The Spout player is registered with the Media Framework"), Factory))
	{
		return false;
	}
	TestTrue(TEXT("Player name"), Factory->GetPlayerName() == SpoutMedia::PlayerName);
	TestTrue(TEXT("Windows is supported"), Factory->GetSupportedPlatforms().Contains(TEXT("Windows")));
	TestTrue(TEXT("Video samples are supported"), Factory->SupportsFeature(EMediaFeature::VideoSamples));
	TestFalse(TEXT("Audio samples are not"), Factory->SupportsFeature(EMediaFeature::AudioSamples));
	TestTrue(TEXT("spout:// URLs play"), Factory->CanPlayUrl(TEXT("spout://Some Sender"), nullptr, nullptr, nullptr));
	TestTrue(TEXT("The scheme ignores case"), Factory->CanPlayUrl(TEXT("SPOUT://Some Sender"), nullptr, nullptr, nullptr));
	TArray<FText> Errors;
	TestFalse(TEXT("A URL with no sender name does not play"), Factory->CanPlayUrl(TEXT("spout://"), nullptr, nullptr, &Errors));
	TestEqual(TEXT("and says why"), Errors.Num(), 1);
	TestFalse(TEXT("Other schemes do not play"), Factory->CanPlayUrl(TEXT("file://C:/movie.mp4"), nullptr, nullptr, nullptr));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSpoutMediaPlayerFrames, "SpoutPlugin.Media.PlayerReceivesSenderFrames", SPOUT_MEDIA_FLAGS)
bool FSpoutMediaPlayerFrames::RunTest(const FString& Parameters)
{
	using namespace SpoutMediaTests;

	IMediaPlayerFactory* Factory = SpoutPlayerFactory();
	if (!TestNotNull(TEXT("The Spout player is registered"), Factory))
	{
		return false;
	}
	const FName Name = UniqueName(TEXT("Player"));
	TStrongObjectPtr<USpoutMediaSource> Source(NewObject<USpoutMediaSource>(GetTransientPackage()));
	Source->SenderName = Name;
	Source->ColorSpace = ESpoutColorSpace::Linear;
	Source->bAsyncReceive = false;

	FRecordingSink Sink;
	TSharedPtr<IMediaPlayer, ESPMode::ThreadSafe> Player = Factory->CreatePlayer(Sink);
	if (!TestTrue(TEXT("The factory creates a player"), Player.IsValid())
		|| !TestTrue(TEXT("The player opens the source's URL"), Player->Open(Source->GetUrl(), Source.Get())))
	{
		return false;
	}
	TestTrue(TEXT("Opening reports MediaOpened"), Sink.Events.Contains(EMediaEvent::MediaOpened));
	TestEqual(TEXT("One video track"), Player->GetTracks().GetNumTracks(EMediaTrackType::Video), 1);
	TestEqual(TEXT("No audio track"), Player->GetTracks().GetNumTracks(EMediaTrackType::Audio), 0);
	TestTrue(TEXT("Rate 1 plays"), Player->GetControls().SetRate(1.0f));
	TestTrue(TEXT("The player is playing"), Player->GetControls().GetState() == EMediaState::Playing);

	const FTimespan Tick = FTimespan::FromMilliseconds(16.0);
	TSharedPtr<IMediaTextureSample, ESPMode::ThreadSafe> Sample;
	Player->TickFetch(Tick, FTimespan::Zero());
	FlushRenderingCommands();
	TestFalse(TEXT("No frame while no sender of that name runs"), Player->GetSamples().FetchVideo(TRange<FTimespan>::All(), Sample));

	const TArray<FColor> Want = VariedPattern();
	TStrongObjectPtr<UTextureRenderTarget2D> Target(NewTarget(PF_B8G8R8A8));
	TestTrue(TEXT("The test frame is uploaded"), Fill(Target.Get(), Want));
	TestTrue(TEXT("The sender starts"), Send(Name, Target.Get()));

	Player->TickFetch(Tick, FTimespan::Zero());
	FlushRenderingCommands();
	if (TestTrue(TEXT("A frame once the sender runs"), Player->GetSamples().FetchVideo(TRange<FTimespan>::All(), Sample)) && Sample.IsValid())
	{
		TestTrue(TEXT("The frame has the sender's size"), Sample->GetDim() == FIntPoint(W, H));
		TestTrue(TEXT("The frame has the sender's format"), Sample->GetFormat() == EMediaTextureSampleFormat::CharBGRA);
		TestFalse(TEXT("A Linear receive gives a linear frame"), Sample->IsOutputSrgb());
		TArray<FColor> Got;
		FIntPoint GotSize;
		ReadTexels([Sample]() { return Sample->GetTexture(); }, Got, GotSize);
		const FString Mismatch = FirstMismatch(Got, GotSize, Want, 0, true);
		TestTrue(FString::Printf(TEXT("The frame holds the sender's texels, alpha included (%s)"), *Mismatch), Mismatch.IsEmpty());
	}
	Sample.Reset();

	// Each fetch moves the time forward, even with no elapsed time, so the newest frame is always the one shown.
	const FTimespan Before = Player->GetControls().GetTime();
	Player->TickFetch(FTimespan::Zero(), FTimespan::Zero());
	FlushRenderingCommands();
	TestTrue(TEXT("Time moves forward on every fetch"), Player->GetControls().GetTime() > Before);
	// A Media Player with a Time Delay asks for earlier times; the frame is moved back so the Media Texture shows it.
	const FTimespan Delayed = Player->GetControls().GetTime() - FTimespan::FromSeconds(1.0);
	if (TestTrue(TEXT("A frame for a delayed request"), Player->GetSamples().FetchVideo(TRange<FTimespan>::AtMost(Delayed), Sample))
		&& Sample.IsValid())
	{
		TestTrue(TEXT("A delayed request gets a frame no later than it asks for"), Sample->GetTime().Time <= Delayed);
	}
	Sample.Reset();

	TestTrue(TEXT("Rate 0 pauses"), Player->GetControls().SetRate(0.0f));
	Player->TickFetch(Tick, FTimespan::Zero());
	FlushRenderingCommands();
	TestFalse(TEXT("No new frame while paused"), Player->GetSamples().FetchVideo(TRange<FTimespan>::All(), Sample));

	Player->Close();
	TestTrue(TEXT("Closing reports MediaClosed"), Sink.Events.Contains(EMediaEvent::MediaClosed));
	TestTrue(TEXT("The player is closed"), Player->GetControls().GetState() == EMediaState::Closed);
	Player.Reset();
	USpoutBPFunctionLibrary::CloseSender(Name);
	FlushRenderingCommands();
	return true;
}

namespace SpoutMediaTests
{
	/**
	 * A Media Player shows a running sender through its Media Texture, opened either with a Spout Media Source or
	 * with a spout:// URL (which uses the default settings).
	 */
	bool RunMediaTextureTest(FAutomationTestBase& Test, bool bOpenByUrl)
	{
		struct FState
		{
			FName Name;
			TArray<FColor> Want;
			TStrongObjectPtr<UTextureRenderTarget2D> Target;
			TStrongObjectPtr<USpoutMediaSource> Source;
			TStrongObjectPtr<UMediaPlayer> Player;
			TStrongObjectPtr<UMediaTexture> Texture;
			double Deadline = 0.0;
			FString Problem;
		};
		TSharedRef<FState> State = MakeShared<FState>();
		State->Name = UniqueName(bOpenByUrl ? TEXT("TextureUrl") : TEXT("Texture"));
		State->Want = ExtremePattern();
		State->Target.Reset(NewTarget(PF_B8G8R8A8));
		Test.TestTrue(TEXT("The test frame is uploaded"), Fill(State->Target.Get(), State->Want));
		if (!Test.TestTrue(TEXT("The sender starts"), Send(State->Name, State->Target.Get())))
		{
			USpoutBPFunctionLibrary::CloseSender(State->Name);
			return false;
		}

		// The asset's defaults (Auto color space, async receive), as a user would first use it. A URL carries no
		// options, so the player falls back to the same defaults.
		State->Source.Reset(NewObject<USpoutMediaSource>(GetTransientPackage()));
		State->Source->SenderName = State->Name;
		State->Player.Reset(NewObject<UMediaPlayer>(GetTransientPackage()));
		State->Player->PlayOnOpen = true;
		State->Texture.Reset(NewObject<UMediaTexture>(GetTransientPackage()));
		State->Texture->SetMediaPlayer(State->Player.Get());
		State->Texture->UpdateResource();
		// The URL is written out as the documentation describes it, not taken from the asset.
		const FString Url = FString::Printf(TEXT("spout://%s"), *State->Name.ToString());
		const bool bOpened = bOpenByUrl
			? Test.TestTrue(TEXT("The Media Player opens the spout:// URL"), State->Player->OpenUrl(Url))
			: Test.TestTrue(TEXT("The Media Player opens the Spout Media Source"), State->Player->OpenSource(State->Source.Get()));
		if (!bOpened)
		{
			State->Texture->SetMediaPlayer(nullptr);
			USpoutBPFunctionLibrary::CloseSender(State->Name);
			FlushRenderingCommands();
			return false;
		}
		State->Deadline = FPlatformTime::Seconds() + 20.0;

		ADD_LATENT_AUTOMATION_COMMAND(FFunctionLatentCommand([&Test, State]() -> bool
		{
			// The sender keeps publishing, as a running application does.
			Send(State->Name, State->Target.Get());
			bool bShown = false;
			if (State->Player->IsPlaying())
			{
				TArray<FColor> Got;
				FIntPoint GotSize;
				ReadResource(State->Texture->GetResource(), Got, GotSize);
				// The Media Texture may convert the frame to its own output, so only the color extremes are compared.
				State->Problem = FirstMismatch(Got, GotSize, State->Want, 2, /*bCompareAlpha*/ false);
				bShown = State->Problem.IsEmpty();
			}
			else
			{
				State->Problem = TEXT("the Media Player is not playing");
			}
			if (!bShown && FPlatformTime::Seconds() < State->Deadline)
			{
				return false;
			}
			Test.TestTrue(FString::Printf(TEXT("The Media Texture shows the sender's frame (%s)"), *State->Problem), bShown);
			Test.TestTrue(TEXT("The Media Player uses the Spout player"), State->Player->GetPlayerName() == SpoutMedia::PlayerName);
			State->Player->Close();
			State->Texture->SetMediaPlayer(nullptr);
			USpoutBPFunctionLibrary::CloseSender(State->Name);
			FlushRenderingCommands();
			return true;
		}));
		return true;
	}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSpoutMediaTextureShowsSender, "SpoutPlugin.Media.MediaTextureShowsSender", SPOUT_MEDIA_LATENT_FLAGS)
bool FSpoutMediaTextureShowsSender::RunTest(const FString& Parameters)
{
	return SpoutMediaTests::RunMediaTextureTest(*this, /*bOpenByUrl*/ false);
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSpoutMediaTextureShowsSenderByUrl, "SpoutPlugin.Media.MediaTextureShowsSenderByUrl", SPOUT_MEDIA_LATENT_FLAGS)
bool FSpoutMediaTextureShowsSenderByUrl::RunTest(const FString& Parameters)
{
	return SpoutMediaTests::RunMediaTextureTest(*this, /*bOpenByUrl*/ true);
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSpoutMediaOutputSettings, "SpoutPlugin.Media.OutputNameAndCaptureSettings", SPOUT_MEDIA_FLAGS)
bool FSpoutMediaOutputSettings::RunTest(const FString& Parameters)
{
	const FName AssetName = MakeUniqueObjectName(GetTransientPackage(), USpoutMediaOutput::StaticClass(), FName(TEXT("SpoutMediaTestOutput")));
	USpoutMediaOutput* Output = NewObject<USpoutMediaOutput>(GetTransientPackage(), AssetName);
	const UMediaOutput* Base = Output;
	FString Reason;
	TestTrue(TEXT("A new output starts with Alpha Auto, so a captured viewport is opaque"), Output->OutputOptions.Alpha == ESpoutSendAlpha::Auto);
	TestTrue(TEXT("With no sender name, the sender is named after the asset"), Output->GetEffectiveSenderName() == AssetName);
	TestTrue(TEXT("which is valid"), Base->Validate(Reason));
	Output->SenderName = FName(TEXT("Spout Media Output Test"));
	TestTrue(TEXT("A sender name is used as it is"), Output->GetEffectiveSenderName() == FName(TEXT("Spout Media Output Test")));
	Output->SenderName = FName(*FString::ChrN(300, TEXT('x')));
	TestFalse(TEXT("A name longer than Spout allows does not validate"), Base->Validate(Reason));
	TestFalse(TEXT("and says why"), Reason.IsEmpty());

	TestTrue(TEXT("The capture keeps the source's size"), Base->GetRequestedSize() == UMediaOutput::RequestCaptureSourceSize);
	TestTrue(TEXT("Render targets are captured with the custom path"),
		Base->GetConversionOperation(EMediaCaptureSourceType::RENDER_TARGET) == EMediaCaptureConversionOperation::CUSTOM);
	TestTrue(TEXT("Viewports are captured with the custom path"),
		Base->GetConversionOperation(EMediaCaptureSourceType::SCENE_VIEWPORT) == EMediaCaptureConversionOperation::CUSTOM);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSpoutMediaOutputCapture, "SpoutPlugin.Media.OutputCapturePublishesRenderTarget", SPOUT_MEDIA_LATENT_FLAGS)
bool FSpoutMediaOutputCapture::RunTest(const FString& Parameters)
{
	using namespace SpoutMediaTests;

	struct FState
	{
		FName Name;
		TArray<FColor> Want;
		TStrongObjectPtr<USpoutMediaOutput> Output;
		TStrongObjectPtr<UMediaCapture> Capture;
		TStrongObjectPtr<UTextureRenderTarget2D> Target;
		UTexture2D* Received = nullptr;
		double Deadline = 0.0;
		FString Problem;
	};
	TSharedRef<FState> State = MakeShared<FState>();
	State->Name = UniqueName(TEXT("Output"));
	State->Want = ExtremePattern();
	State->Output.Reset(NewObject<USpoutMediaOutput>(GetTransientPackage()));
	State->Output->SenderName = State->Name;

	// A render target in the format the output asks for, so Media Capture does not convert it.
	const EPixelFormat Format = State->Output->GetRequestedPixelFormat();
	State->Target.Reset(NewTarget(Format));
	if (!Fill(State->Target.Get(), State->Want))
	{
		AddInfo(FString::Printf(TEXT("Skipped: the back buffer format %s is not one this test packs."), GetPixelFormatString(Format)));
		return true;
	}
	State->Capture.Reset(State->Output->CreateMediaCapture());
	if (!TestNotNull(TEXT("The output creates a Media Capture"), State->Capture.Get()))
	{
		return false;
	}
	FMediaCaptureOptions Options;
	Options.bSkipFrameWhenRunningExpensiveTasks = false;
	if (!TestTrue(TEXT("The capture of a render target starts"), State->Capture->CaptureTextureRenderTarget2D(State->Target.Get(), Options)))
	{
		return false;
	}
	State->Deadline = FPlatformTime::Seconds() + 20.0;

	ADD_LATENT_AUTOMATION_COMMAND(FFunctionLatentCommand([this, State]() -> bool
	{
		bool bReceived = false;
		if (State->Capture->GetState() != EMediaCaptureState::Capturing)
		{
			State->Problem = FString::Printf(TEXT("capture state %d"), int32(State->Capture->GetState()));
		}
		else if (UTexture2D* Texture = Receive(State->Name))
		{
			State->Received = Texture;
			TArray<FColor> Got;
			FIntPoint GotSize;
			ReadResource(Texture->GetResource(), Got, GotSize);
			State->Problem = FirstMismatch(Got, GotSize, State->Want, 1, /*bCompareAlpha*/ true);
			bReceived = State->Problem.IsEmpty();
		}
		else
		{
			State->Problem = TEXT("no sender of that name yet");
		}
		if (!bReceived && FPlatformTime::Seconds() < State->Deadline)
		{
			return false;
		}
		TestTrue(FString::Printf(TEXT("The captured render target is published as the sender, alpha included (%s)"), *State->Problem), bReceived);
		if (State->Received)
		{
			CloseReceiver(State->Name, State->Received);
		}
		State->Capture->StopCapture(/*bAllowPendingFrameToBeProcess*/ false);
		State->Deadline = FPlatformTime::Seconds() + 10.0;
		return true;
	}));

	ADD_LATENT_AUTOMATION_COMMAND(FFunctionLatentCommand([this, State]() -> bool
	{
		const bool bListed = SenderListed(State->Name);
		if (bListed && FPlatformTime::Seconds() < State->Deadline)
		{
			return false;
		}
		TestFalse(TEXT("Stopping the capture closes the sender"), bListed);
		TestTrue(TEXT("The capture is stopped"), State->Capture->GetState() == EMediaCaptureState::Stopped);
		return true;
	}));
	return true;
}

#endif // SPOUT_WITH_TESTS && PLATFORM_WINDOWS
