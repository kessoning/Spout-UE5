// Copyright (c) 2026 Giovanni Muzio (Kesson)
// SPDX-License-Identifier: MIT
// Spout plugin for Unreal Engine 5 - https://github.com/kessoning/Spout-UE5

#pragma once

#include "CoreMinimal.h"
#include "Factories/Factory.h"

#include "SpoutMediaFactories.generated.h"

/** Creates Spout Media Source assets from the Content Browser's Media menu. */
UCLASS(hidecategories = Object)
class USpoutMediaSourceFactoryNew : public UFactory
{
	GENERATED_BODY()

public:
	USpoutMediaSourceFactoryNew();

	//~ UFactory interface
	virtual UObject* FactoryCreateNew(UClass* InClass, UObject* InParent, FName InName, EObjectFlags Flags, UObject* Context,
		FFeedbackContext* Warn) override;
	virtual uint32 GetMenuCategories() const override;
	virtual bool ShouldShowInNewMenu() const override { return true; }
};

/** Creates Spout Media Output assets from the Content Browser's Media menu. */
UCLASS(hidecategories = Object)
class USpoutMediaOutputFactoryNew : public UFactory
{
	GENERATED_BODY()

public:
	USpoutMediaOutputFactoryNew();

	//~ UFactory interface
	virtual UObject* FactoryCreateNew(UClass* InClass, UObject* InParent, FName InName, EObjectFlags Flags, UObject* Context,
		FFeedbackContext* Warn) override;
	virtual uint32 GetMenuCategories() const override;
	virtual bool ShouldShowInNewMenu() const override { return true; }
};
