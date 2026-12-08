// Copyright (c) 2026 Giovanni Muzio (Kesson)
// SPDX-License-Identifier: MIT
// Spout plugin for Unreal Engine 5 - https://github.com/kessoning/Spout-UE5

#include "SpoutMediaPlayer.h"

#include "Async/Async.h"
#include "Engine/Texture2D.h"
#include "IMediaEventSink.h"
#include "IMediaOptions.h"
#include "ProfilingDebugging/CpuProfilerTrace.h"
#include "RenderingThread.h"
#include "SpoutMediaBridge.h"
#include "SpoutMediaLog.h"
#include "SpoutMediaSource.h"
#include "TextureResource.h"
#include "UObject/Package.h"

#include UE_INLINE_GENERATED_CPP_BY_NAME(SpoutMediaPlayer)

#define LOCTEXT_NAMESPACE "SpoutMediaPlayer"

DEFINE_LOG_CATEGORY(LogSpoutMedia);

const FGuid SpoutMedia::PlayerGuid(0x5B0A7E21, 0x4C3F49D8, 0x9E1A62B4, 0xD07C3F95);
const FName SpoutMedia::PlayerName(TEXT("SpoutMedia"));

namespace
{
	/** The Media Framework sample format of a received texture, if the Media Texture can show it without conversion. */
	bool SampleFormatFor(EPixelFormat Format, EMediaTextureSampleFormat& OutFormat)
	{
		switch (Format)
		{
		case PF_B8G8R8A8: OutFormat = EMediaTextureSampleFormat::CharBGRA; return true;
		case PF_R8G8B8A8: OutFormat = EMediaTextureSampleFormat::CharRGBA; return true;
		case PF_A2B10G10R10: OutFormat = EMediaTextureSampleFormat::CharBGR10A2; return true;
		case PF_FloatRGBA: OutFormat = EMediaTextureSampleFormat::FloatRGBA; return true;
		default: return false;
		}
	}

	bool IsQuietResult(ESpoutReceiveResult Result)
	{
		// Waiting for a sender to appear is the normal state of a player opened before its sender.
		return Result == ESpoutReceiveResult::NoSender || Result == ESpoutReceiveResult::Busy;
	}
}

// FSpoutMediaSamples

void FSpoutMediaSamples::SetPending(const TSharedRef<FSpoutMediaTextureSample, ESPMode::ThreadSafe>& Sample)
{
	FScopeLock ScopeLock(&Lock);
	Pending = Sample;
}

bool FSpoutMediaSamples::FetchVideo(TRange<FTimespan> TimeRange, TSharedPtr<IMediaTextureSample, ESPMode::ThreadSafe>& OutSample)
{
	// A live stream: the newest frame is the one to show, whatever the requested range. Its time is the player's
	// time when it was received. A Media Player with a Time Delay asks for times that much earlier, and the Media
	// Texture skips samples later than the time it renders, so the time is moved back to the end of the range: the
	// frame is shown at once and the delay is ignored. Delaying frames would need a pool deep enough to hold them,
	// and the player keeps only two textures, each overwritten two frames later.
	FScopeLock ScopeLock(&Lock);
	if (!Pending.IsValid())
	{
		return false;
	}
	if (TimeRange.HasUpperBound())
	{
		Pending->ClampTime(TimeRange.GetUpperBoundValue());
	}
	OutSample = MoveTemp(Pending);
	Pending.Reset();
	return true;
}

bool FSpoutMediaSamples::PeekVideoSampleTime(FMediaTimeStamp& TimeStamp)
{
	return false;
}

void FSpoutMediaSamples::FlushSamples()
{
	FScopeLock ScopeLock(&Lock);
	Pending.Reset();
}

// FSpoutMediaPlayer

FSpoutMediaPlayer::FSpoutMediaPlayer(IMediaEventSink& InEventSink)
	: EventSink(InEventSink)
	, Samples(MakeShared<FSpoutMediaSamples, ESPMode::ThreadSafe>())
{
}

FSpoutMediaPlayer::~FSpoutMediaPlayer()
{
	// No events here: the facade may be destroying the sink. Close sends them when the facade closes the player.
	Release();
}

bool FSpoutMediaPlayer::Open(const FString& InUrl, const IMediaOptions* Options)
{
	Close();
	if (!IsInGameThread())
	{
		UE_LOG(LogSpoutMedia, Warning, TEXT("Spout Media Source: '%s' can only be opened on the game thread."), *InUrl);
		return false;
	}

	const FString Prefix = FString(USpoutMediaSource::UrlScheme) + TEXT("://");
	if (!InUrl.StartsWith(Prefix, ESearchCase::IgnoreCase) || InUrl.Len() == Prefix.Len())
	{
		UE_LOG(LogSpoutMedia, Warning, TEXT("Spout Media Source: '%s' is not a Spout URL (spout://<sender name>)."), *InUrl);
		return false;
	}

	Url = InUrl;
	SenderName = FName(*InUrl.RightChop(Prefix.Len()));
	ColorSpace = ESpoutColorSpace::Auto;
	Alpha = ESpoutReceiveAlpha::Use;
	bAsyncReceive = true;
	if (Options)
	{
		ColorSpace = static_cast<ESpoutColorSpace>(Options->GetMediaOption(USpoutMediaSource::ColorSpaceOption, static_cast<int64>(ColorSpace)));
		Alpha = static_cast<ESpoutReceiveAlpha>(Options->GetMediaOption(USpoutMediaSource::AlphaOption, static_cast<int64>(Alpha)));
		bAsyncReceive = Options->GetMediaOption(USpoutMediaSource::AsyncReceiveOption, bAsyncReceive);
	}

	Lease = NewObject<USpoutMediaReceiveLease>(GetTransientPackage());
	Lease->AddToRoot();
	FramePool = MakeShared<SpoutMediaBridge::FFramePool, ESPMode::ThreadSafe>();
	State = EMediaState::Stopped;
	CurrentTime = FTimespan::Zero();
	LastDim = FIntPoint::ZeroValue;
	LastResult.Reset();

	EventSink.ReceiveMediaEvent(EMediaEvent::TracksChanged);
	EventSink.ReceiveMediaEvent(EMediaEvent::MediaOpened);
	return true;
}

void FSpoutMediaPlayer::Close()
{
	if (State == EMediaState::Closed)
	{
		return;
	}
	Release();
	Samples->FlushSamples();
	State = EMediaState::Closed;
	Url.Reset();
	LastDim = FIntPoint::ZeroValue;
	LastResult.Reset();

	EventSink.ReceiveMediaEvent(EMediaEvent::TracksChanged);
	EventSink.ReceiveMediaEvent(EMediaEvent::MediaClosed);
}

void FSpoutMediaPlayer::Release()
{
	USpoutMediaReceiveLease* OldLease = Lease;
	const FName OldName = SenderName;
	Lease = nullptr;
	SenderName = NAME_None;
	// Frames already queued to the render thread keep the pool alive until they have run.
	FramePool.Reset();
	if (!OldLease)
	{
		return;
	}

	auto ReleaseOnGameThread = [OldLease, OldName]()
	{
		if (!OldName.IsNone())
		{
			SpoutMediaBridge::ReleaseReceiver(OldName, OldLease);
		}
		OldLease->RemoveFromRoot();
	};
	if (IsInGameThread())
	{
		ReleaseOnGameThread();
	}
	else
	{
		AsyncTask(ENamedThreads::GameThread, MoveTemp(ReleaseOnGameThread));
	}
}

FString FSpoutMediaPlayer::GetInfo() const
{
	if (State == EMediaState::Closed)
	{
		return FString();
	}
	return FString::Printf(TEXT("Spout sender: %s\nSize: %d x %d\n"), *SenderName.ToString(), LastDim.X, LastDim.Y);
}

FString FSpoutMediaPlayer::GetStats() const
{
	if (!LastResult.IsSet())
	{
		return FString();
	}
	return SpoutMediaBridge::DescribeResult(LastResult.GetValue());
}

void FSpoutMediaPlayer::TickInput(FTimespan DeltaTime, FTimespan Timecode)
{
}

void FSpoutMediaPlayer::TickFetch(FTimespan DeltaTime, FTimespan Timecode)
{
	if (State != EMediaState::Playing || !Lease || !FramePool.IsValid() || !IsInGameThread())
	{
		return;
	}
	TRACE_CPUPROFILER_EVENT_SCOPE(Spout_MediaPlayerTickFetch);

	// Strictly increasing, so the facade and the Media Texture always take the newest frame.
	CurrentTime += DeltaTime > FTimespan::Zero() ? DeltaTime : FTimespan(1);

	UTexture2D* Texture = nullptr;
	ESpoutReceiveResult Result = ESpoutReceiveResult::Accepted;
	const bool bReceived = SpoutMediaBridge::Receive(SenderName, ColorSpace, Alpha, bAsyncReceive, Lease, Texture, Result);
	if (!LastResult.IsSet() || LastResult.GetValue() != Result)
	{
		if (Result != ESpoutReceiveResult::Accepted)
		{
			if (IsQuietResult(Result))
			{
				UE_LOG(LogSpoutMedia, Log, TEXT("Spout Media Source '%s': %s"), *SenderName.ToString(), *SpoutMediaBridge::DescribeResult(Result));
			}
			else
			{
				UE_LOG(LogSpoutMedia, Warning, TEXT("Spout Media Source '%s': %s"), *SenderName.ToString(), *SpoutMediaBridge::DescribeResult(Result));
			}
		}
		LastResult = Result;
	}
	// A refused or empty receive keeps the last frame on the Media Texture.
	if (!bReceived || !Texture || !Texture->GetResource())
	{
		return;
	}

	EMediaTextureSampleFormat SampleFormat;
	const EPixelFormat PixelFormat = Texture->GetPixelFormat();
	if (!SampleFormatFor(PixelFormat, SampleFormat))
	{
		return;
	}
	const FIntPoint Dim(Texture->GetSizeX(), Texture->GetSizeY());
	if (Dim.X <= 0 || Dim.Y <= 0)
	{
		return;
	}
	if (Dim != LastDim)
	{
		LastDim = Dim;
		EventSink.ReceiveMediaEvent(EMediaEvent::TracksChanged);
	}

	// Only 8-bit textures carry an sRGB view; 10-bit and float frames are linear (sRGB 10-bit frames arrive decoded).
	const bool bSrgb = Texture->SRGB && (SampleFormat == EMediaTextureSampleFormat::CharBGRA || SampleFormat == EMediaTextureSampleFormat::CharRGBA);
	const uint32 Stride = static_cast<uint32>(Dim.X) * GPixelFormats[PixelFormat].BlockBytes;
	TSharedRef<FSpoutMediaTextureSample, ESPMode::ThreadSafe> Sample =
		MakeShared<FSpoutMediaTextureSample, ESPMode::ThreadSafe>(Dim, SampleFormat, Stride, bSrgb, CurrentTime);

	// The Media Texture renders this sample later in the frame, from a render command enqueued after this one.
	FTextureResource* Resource = Texture->GetResource();
	ENQUEUE_RENDER_COMMAND(SpoutMediaCopyFrame)([Sample, Pool = FramePool, Resource](FRHICommandListImmediate& RHICmdList)
	{
		TRACE_CPUPROFILER_EVENT_SCOPE(Spout_MediaPlayerCopyFrame);
		FRHITexture* Source = Resource->GetTextureRHI().GetReference();
		SpoutMediaBridge::FCopiedFrame Frame = SpoutMediaBridge::CopyFrame_RenderThread(RHICmdList, Source, *Pool);
		// Without a copy the sample shows the receiver's own texture, never nothing (a sample with no texture clears
		// the Media Texture).
		Sample->SetTexture_RenderThread(Frame.Texture.IsValid() ? Frame.Texture : FTextureRHIRef(Source));
	});
	Samples->SetPending(Sample);
}

bool FSpoutMediaPlayer::CanControl(EMediaControl Control) const
{
	switch (Control)
	{
	case EMediaControl::Pause: return State == EMediaState::Playing;
	case EMediaControl::Resume: return State == EMediaState::Paused || State == EMediaState::Stopped;
	default: return false;
	}
}

TRangeSet<float> FSpoutMediaPlayer::GetSupportedRates(EMediaRateThinning Thinning) const
{
	TRangeSet<float> Rates;
	Rates.Add(TRange<float>(0.0f));
	Rates.Add(TRange<float>(1.0f));
	return Rates;
}

bool FSpoutMediaPlayer::SetRate(float Rate)
{
	if (State == EMediaState::Closed)
	{
		return false;
	}
	if (Rate == 1.0f)
	{
		if (State != EMediaState::Playing)
		{
			State = EMediaState::Playing;
			EventSink.ReceiveMediaEvent(EMediaEvent::PlaybackResumed);
		}
		return true;
	}
	if (Rate == 0.0f)
	{
		if (State == EMediaState::Playing)
		{
			State = EMediaState::Paused;
			EventSink.ReceiveMediaEvent(EMediaEvent::PlaybackSuspended);
		}
		return true;
	}
	return false;
}

bool FSpoutMediaPlayer::IsVideoTrack(EMediaTrackType TrackType, int32 TrackIndex) const
{
	return State != EMediaState::Closed && TrackType == EMediaTrackType::Video && TrackIndex == 0;
}

int32 FSpoutMediaPlayer::GetNumTracks(EMediaTrackType TrackType) const
{
	return State != EMediaState::Closed && TrackType == EMediaTrackType::Video ? 1 : 0;
}

int32 FSpoutMediaPlayer::GetNumTrackFormats(EMediaTrackType TrackType, int32 TrackIndex) const
{
	return IsVideoTrack(TrackType, TrackIndex) ? 1 : 0;
}

int32 FSpoutMediaPlayer::GetSelectedTrack(EMediaTrackType TrackType) const
{
	return State != EMediaState::Closed && TrackType == EMediaTrackType::Video ? 0 : INDEX_NONE;
}

FText FSpoutMediaPlayer::GetTrackDisplayName(EMediaTrackType TrackType, int32 TrackIndex) const
{
	return IsVideoTrack(TrackType, TrackIndex) ? FText::FromName(SenderName) : FText::GetEmpty();
}

int32 FSpoutMediaPlayer::GetTrackFormat(EMediaTrackType TrackType, int32 TrackIndex) const
{
	return IsVideoTrack(TrackType, TrackIndex) ? 0 : INDEX_NONE;
}

FString FSpoutMediaPlayer::GetTrackName(EMediaTrackType TrackType, int32 TrackIndex) const
{
	return IsVideoTrack(TrackType, TrackIndex) ? SenderName.ToString() : FString();
}

bool FSpoutMediaPlayer::GetVideoTrackFormat(int32 TrackIndex, int32 FormatIndex, FMediaVideoTrackFormat& OutFormat) const
{
	if (!IsVideoTrack(EMediaTrackType::Video, TrackIndex) || FormatIndex != 0)
	{
		return false;
	}
	// Spout does not publish a frame rate; 0 means unknown.
	OutFormat.Dim = LastDim;
	OutFormat.FrameRate = 0.0f;
	OutFormat.FrameRates = TRange<float>(0.0f);
	OutFormat.TypeName = TEXT("Spout");
	return true;
}

bool FSpoutMediaPlayer::SelectTrack(EMediaTrackType TrackType, int32 TrackIndex)
{
	if (TrackType == EMediaTrackType::Video)
	{
		return TrackIndex == 0;
	}
	return TrackIndex == INDEX_NONE;
}

bool FSpoutMediaPlayer::SetTrackFormat(EMediaTrackType TrackType, int32 TrackIndex, int32 FormatIndex)
{
	return IsVideoTrack(TrackType, TrackIndex) && FormatIndex == 0;
}

#undef LOCTEXT_NAMESPACE
