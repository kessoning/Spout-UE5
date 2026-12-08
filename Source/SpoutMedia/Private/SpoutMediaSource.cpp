// Copyright (c) 2026 Giovanni Muzio (Kesson)
// SPDX-License-Identifier: MIT
// Spout plugin for Unreal Engine 5 - https://github.com/kessoning/Spout-UE5

#include "SpoutMediaSource.h"

#include "SpoutMediaBridge.h"
#include "SpoutMediaPlayer.h"

#include UE_INLINE_GENERATED_CPP_BY_NAME(SpoutMediaSource)

const TCHAR* const USpoutMediaSource::UrlScheme = TEXT("spout");
const FName USpoutMediaSource::ColorSpaceOption(TEXT("SpoutColorSpace"));
const FName USpoutMediaSource::AlphaOption(TEXT("SpoutAlpha"));
const FName USpoutMediaSource::AsyncReceiveOption(TEXT("SpoutAsyncReceive"));

FString USpoutMediaSource::GetUrl() const
{
	return FString::Printf(TEXT("%s://%s"), UrlScheme, *SenderName.ToString());
}

bool USpoutMediaSource::Validate() const
{
	return SpoutMediaBridge::IsValidSenderName(SenderName);
}

FName USpoutMediaSource::GetDesiredPlayerName() const
{
	// Only the Spout player can open spout:// URLs, whatever the per-platform player overrides say.
	return SpoutMedia::PlayerName;
}

bool USpoutMediaSource::GetMediaOption(const FName& Key, bool DefaultValue) const
{
	if (Key == AsyncReceiveOption)
	{
		return bAsyncReceive;
	}
	return Super::GetMediaOption(Key, DefaultValue);
}

int64 USpoutMediaSource::GetMediaOption(const FName& Key, int64 DefaultValue) const
{
	if (Key == ColorSpaceOption)
	{
		return static_cast<int64>(ColorSpace);
	}
	if (Key == AlphaOption)
	{
		return static_cast<int64>(Alpha);
	}
	return Super::GetMediaOption(Key, DefaultValue);
}

bool USpoutMediaSource::HasMediaOption(const FName& Key) const
{
	return Key == ColorSpaceOption || Key == AlphaOption || Key == AsyncReceiveOption || Super::HasMediaOption(Key);
}
