// Copyright (c) 2026 Giovanni Muzio (Kesson)
// SPDX-License-Identifier: MIT
// Spout plugin for Unreal Engine 5 - https://github.com/kessoning/Spout-UE5

#include "IMediaModule.h"
#include "IMediaPlayerFactory.h"
#include "Modules/ModuleManager.h"
#include "SpoutMediaPlayer.h"
#include "SpoutMediaSource.h"

#define LOCTEXT_NAMESPACE "SpoutMediaModule"

/** Registers the Spout player with the Media Framework, so Media Players can open Spout Media Sources. */
class FSpoutMediaModule final : public IModuleInterface, public IMediaPlayerFactory
{
public:
	//~ IMediaPlayerFactory interface

	virtual bool CanPlayUrl(const FString& Url, const IMediaOptions* Options, TArray<FText>* OutWarnings, TArray<FText>* OutErrors) const override
	{
		FString Scheme;
		FString Location;
		if (!Url.Split(TEXT("://"), &Scheme, &Location) || !Scheme.Equals(USpoutMediaSource::UrlScheme, ESearchCase::IgnoreCase))
		{
			if (OutErrors)
			{
				OutErrors->Add(LOCTEXT("NotSpoutUrl", "Only spout://<sender name> URLs can be played by the Spout player."));
			}
			return false;
		}
		if (Location.IsEmpty())
		{
			if (OutErrors)
			{
				OutErrors->Add(LOCTEXT("NoSenderName", "The Spout URL has no sender name."));
			}
			return false;
		}
		return true;
	}

	virtual TSharedPtr<IMediaPlayer, ESPMode::ThreadSafe> CreatePlayer(IMediaEventSink& EventSink) override
	{
		return MakeShared<FSpoutMediaPlayer, ESPMode::ThreadSafe>(EventSink);
	}

	virtual FText GetDisplayName() const override
	{
		return LOCTEXT("PlayerDisplayName", "Spout");
	}

	virtual FName GetPlayerName() const override
	{
		return SpoutMedia::PlayerName;
	}

	virtual FGuid GetPlayerPluginGUID() const override
	{
		return SpoutMedia::PlayerGuid;
	}

	virtual const TArray<FString>& GetSupportedPlatforms() const override
	{
		return SupportedPlatforms;
	}

	virtual bool SupportsFeature(EMediaFeature Feature) const override
	{
		return Feature == EMediaFeature::VideoSamples || Feature == EMediaFeature::VideoTracks;
	}

	//~ IModuleInterface interface

	virtual void StartupModule() override
	{
		SupportedPlatforms.Add(TEXT("Windows"));
		if (IMediaModule* MediaModule = FModuleManager::LoadModulePtr<IMediaModule>("Media"))
		{
			MediaModule->RegisterPlayerFactory(*this);
		}
	}

	virtual void ShutdownModule() override
	{
		if (IMediaModule* MediaModule = FModuleManager::GetModulePtr<IMediaModule>("Media"))
		{
			MediaModule->UnregisterPlayerFactory(*this);
		}
	}

private:
	TArray<FString> SupportedPlatforms;
};

IMPLEMENT_MODULE(FSpoutMediaModule, SpoutMedia);

#undef LOCTEXT_NAMESPACE
