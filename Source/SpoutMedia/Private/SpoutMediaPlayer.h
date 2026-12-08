// Copyright (c) 2026 Giovanni Muzio (Kesson)
// SPDX-License-Identifier: MIT
// Spout plugin for Unreal Engine 5 - https://github.com/kessoning/Spout-UE5

#pragma once

#include "CoreMinimal.h"
#include "IMediaCache.h"
#include "IMediaControls.h"
#include "IMediaPlayer.h"
#include "IMediaSamples.h"
#include "IMediaTextureSample.h"
#include "IMediaTracks.h"
#include "IMediaView.h"
#include "SpoutBPFunctionLibrary.h"
#include "SpoutSendOptions.h"
#include "UObject/Object.h"

#include "SpoutMediaPlayer.generated.h"

class IMediaEventSink;
namespace SpoutMediaBridge { struct FFramePool; }

namespace SpoutMedia
{
	/** The player's identity, shared by the factory and the players it creates. */
	extern const FGuid PlayerGuid;
	extern const FName PlayerName;
}

/**
 * The consumer a Spout Media Source's player is registered as on its receiver session, so the session stays open while
 * the player plays and closes when the last of its users releases it. Rooted while the player holds it.
 */
UCLASS(Transient)
class USpoutMediaReceiveLease final : public UObject
{
	GENERATED_BODY()
};

/**
 * One received frame, handed to the Media Texture. Its size, format and colour encoding are fixed on the game thread,
 * where the Media Texture reads them; the texture is filled on the render thread, before the Media Texture renders.
 */
class FSpoutMediaTextureSample final : public IMediaTextureSample
{
public:
	FSpoutMediaTextureSample(FIntPoint InDim, EMediaTextureSampleFormat InFormat, uint32 InStride, bool bInSrgb, FTimespan InTime)
		: Dim(InDim), Format(InFormat), Stride(InStride), bSrgb(bInSrgb), Time(InTime)
	{
	}

	//~ IMediaTextureSample interface
	virtual const void* GetBuffer() override { return nullptr; }
	virtual FIntPoint GetDim() const override { return Dim; }
	virtual FTimespan GetDuration() const override { return FTimespan(1); }
	virtual EMediaTextureSampleFormat GetFormat() const override { return Format; }
	virtual FIntPoint GetOutputDim() const override { return Dim; }
	virtual uint32 GetStride() const override { return Stride; }
#if WITH_ENGINE
	virtual FRHITexture* GetTexture() const override { return Texture.GetReference(); }
#endif
	virtual FMediaTimeStamp GetTime() const override { return FMediaTimeStamp(Time); }
	virtual bool IsCacheable() const override { return false; }
	virtual bool IsOutputSrgb() const override { return bSrgb; }

	/** Render thread, before the Media Texture renders the sample. */
	void SetTexture_RenderThread(FTextureRHIRef InTexture) { Texture = MoveTemp(InTexture); }

	/** Game thread, before the sample is handed out: moves its time back to Latest when it is later. */
	void ClampTime(FTimespan Latest) { Time = FMath::Min(Time, Latest); }

private:
	FTextureRHIRef Texture;
	FIntPoint Dim;
	EMediaTextureSampleFormat Format;
	uint32 Stride;
	bool bSrgb;
	FTimespan Time;
};

/** The player's sample queue: the newest received frame, handed out once. */
class FSpoutMediaSamples final : public IMediaSamples
{
public:
	/** Game thread: replaces any frame not yet handed out. */
	void SetPending(const TSharedRef<FSpoutMediaTextureSample, ESPMode::ThreadSafe>& Sample);

	//~ IMediaSamples interface
	using IMediaSamples::FetchVideo;
	virtual bool FetchVideo(TRange<FTimespan> TimeRange, TSharedPtr<IMediaTextureSample, ESPMode::ThreadSafe>& OutSample) override;
	virtual bool PeekVideoSampleTime(FMediaTimeStamp& TimeStamp) override;
	virtual void FlushSamples() override;

private:
	FCriticalSection Lock;
	TSharedPtr<FSpoutMediaTextureSample, ESPMode::ThreadSafe> Pending;
};

/**
 * Plays spout://<sender name>: each engine frame, while playing, it receives the sender through the plugin's receiver
 * session and hands the frame to the Media Texture. A live stream: rate 1 or paused, no seeking, no end.
 */
class FSpoutMediaPlayer final
	: public IMediaPlayer
	, protected IMediaCache
	, protected IMediaControls
	, protected IMediaTracks
	, protected IMediaView
{
public:
	explicit FSpoutMediaPlayer(IMediaEventSink& InEventSink);
	virtual ~FSpoutMediaPlayer();

	//~ IMediaPlayer interface
	virtual void Close() override;
	virtual IMediaCache& GetCache() override { return *this; }
	virtual IMediaControls& GetControls() override { return *this; }
	virtual FString GetInfo() const override;
	virtual FGuid GetPlayerPluginGUID() const override { return SpoutMedia::PlayerGuid; }
	virtual IMediaSamples& GetSamples() override { return *Samples; }
	virtual FString GetStats() const override;
	virtual IMediaTracks& GetTracks() override { return *this; }
	virtual FString GetUrl() const override { return Url; }
	virtual IMediaView& GetView() override { return *this; }
	virtual bool Open(const FString& InUrl, const IMediaOptions* Options) override;
	virtual bool Open(const TSharedRef<FArchive, ESPMode::ThreadSafe>& Archive, const FString& OriginalUrl, const IMediaOptions* Options) override { return false; }
	virtual void TickInput(FTimespan DeltaTime, FTimespan Timecode) override;
	virtual void TickFetch(FTimespan DeltaTime, FTimespan Timecode) override;

protected:
	//~ IMediaControls interface
	virtual bool CanControl(EMediaControl Control) const override;
	virtual FTimespan GetDuration() const override { return FTimespan::MaxValue(); }
	virtual float GetRate() const override { return State == EMediaState::Playing ? 1.0f : 0.0f; }
	virtual EMediaState GetState() const override { return State; }
	virtual EMediaStatus GetStatus() const override { return EMediaStatus::None; }
	virtual TRangeSet<float> GetSupportedRates(EMediaRateThinning Thinning) const override;
	virtual FTimespan GetTime() const override { return CurrentTime; }
	virtual bool IsLooping() const override { return false; }
	virtual bool Seek(const FTimespan& Time) override { return false; }
	virtual bool SetLooping(bool Looping) override { return !Looping; }
	virtual bool SetRate(float Rate) override;

	//~ IMediaTracks interface
	virtual bool GetAudioTrackFormat(int32 TrackIndex, int32 FormatIndex, FMediaAudioTrackFormat& OutFormat) const override { return false; }
	virtual int32 GetNumTracks(EMediaTrackType TrackType) const override;
	virtual int32 GetNumTrackFormats(EMediaTrackType TrackType, int32 TrackIndex) const override;
	virtual int32 GetSelectedTrack(EMediaTrackType TrackType) const override;
	virtual FText GetTrackDisplayName(EMediaTrackType TrackType, int32 TrackIndex) const override;
	virtual int32 GetTrackFormat(EMediaTrackType TrackType, int32 TrackIndex) const override;
	virtual FString GetTrackLanguage(EMediaTrackType TrackType, int32 TrackIndex) const override { return FString(); }
	virtual FString GetTrackName(EMediaTrackType TrackType, int32 TrackIndex) const override;
	virtual bool GetVideoTrackFormat(int32 TrackIndex, int32 FormatIndex, FMediaVideoTrackFormat& OutFormat) const override;
	virtual bool SelectTrack(EMediaTrackType TrackType, int32 TrackIndex) override;
	virtual bool SetTrackFormat(EMediaTrackType TrackType, int32 TrackIndex, int32 FormatIndex) override;

private:
	bool IsVideoTrack(EMediaTrackType TrackType, int32 TrackIndex) const;
	/** Gives back the receiver lease and the frame textures. Any thread; the work runs where it must. */
	void Release();

	IMediaEventSink& EventSink;
	TSharedRef<FSpoutMediaSamples, ESPMode::ThreadSafe> Samples;
	TSharedPtr<SpoutMediaBridge::FFramePool, ESPMode::ThreadSafe> FramePool;

	FString Url;
	FName SenderName;
	ESpoutColorSpace ColorSpace = ESpoutColorSpace::Auto;
	ESpoutReceiveAlpha Alpha = ESpoutReceiveAlpha::Use;
	bool bAsyncReceive = true;

	/** Rooted while held; released on the game thread. */
	USpoutMediaReceiveLease* Lease = nullptr;

	EMediaState State = EMediaState::Closed;
	FTimespan CurrentTime = FTimespan::Zero();
	FIntPoint LastDim = FIntPoint::ZeroValue;
	TOptional<ESpoutReceiveResult> LastResult;
};
