// Copyright (c) 2026 Giovanni Muzio (Kesson)
// SPDX-License-Identifier: MIT
// Spout plugin for Unreal Engine 5 - https://github.com/kessoning/Spout-UE5

#include "SpoutMediaFactories.h"

#include "AssetTypeCategories.h"
#include "SpoutMediaOutput.h"
#include "SpoutMediaSource.h"

#include UE_INLINE_GENERATED_CPP_BY_NAME(SpoutMediaFactories)

USpoutMediaSourceFactoryNew::USpoutMediaSourceFactoryNew()
{
	SupportedClass = USpoutMediaSource::StaticClass();
	bCreateNew = true;
	bEditAfterNew = true;
}

UObject* USpoutMediaSourceFactoryNew::FactoryCreateNew(UClass* InClass, UObject* InParent, FName InName, EObjectFlags Flags,
	UObject* Context, FFeedbackContext* Warn)
{
	return NewObject<USpoutMediaSource>(InParent, InClass, InName, Flags);
}

uint32 USpoutMediaSourceFactoryNew::GetMenuCategories() const
{
	return EAssetTypeCategories::Media;
}

USpoutMediaOutputFactoryNew::USpoutMediaOutputFactoryNew()
{
	SupportedClass = USpoutMediaOutput::StaticClass();
	bCreateNew = true;
	bEditAfterNew = true;
}

UObject* USpoutMediaOutputFactoryNew::FactoryCreateNew(UClass* InClass, UObject* InParent, FName InName, EObjectFlags Flags,
	UObject* Context, FFeedbackContext* Warn)
{
	return NewObject<USpoutMediaOutput>(InParent, InClass, InName, Flags);
}

uint32 USpoutMediaOutputFactoryNew::GetMenuCategories() const
{
	return EAssetTypeCategories::Media;
}
