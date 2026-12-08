// Copyright (c) 2025-2026 Giovanni Muzio (Kesson)
// SPDX-License-Identifier: MIT
// Spout plugin for Unreal Engine 5 - https://github.com/kessoning/Spout-UE5

#include "SpoutActorSupport.h"

#include "Engine/Engine.h"
#include "Engine/World.h"
#include "GameFramework/Actor.h"
#include "EngineUtils.h"
#include "SpoutBPFunctionLibrary.h"
#include "SpoutCameraSenderComponent.h"
#include "SpoutSenderActor.h"
#include "UObject/UObjectIterator.h"
#include "SpoutD3DContext.h"
#include "SpoutSdkSafety.h"
#include "SpoutSenderRegistry.h"
#include "SpoutValidation.h"

namespace SpoutActorSupport
{
	namespace
	{
		TMap<FName, TWeakObjectPtr<const UObject>>& SenderClaims()
		{
			static TMap<FName, TWeakObjectPtr<const UObject>> Claims;
			return Claims;
		}

		/** When each name was last released by its holder (FPlatformTime::Seconds). */
		TMap<FName, double>& SenderReleases()
		{
			static TMap<FName, double> Releases;
			return Releases;
		}
	}

	bool IsPublishedByThisProcess(FName Name)
	{
		check(IsInGameThread());
		if (Name.IsNone()) return false;
		if (FSpoutSenderRegistry::Get().Find(Name, ESpoutType::Sender)) return true;
		return USpoutBPFunctionLibrary::GetSpoutStreamStatus(Name, ESpoutType::Sender).bActive;
	}

	bool IsAdvertised(FName Name)
	{
		FSenderStruct Info;
		// The single-name lookup is deprecated for users only because List Spout Senders reports more; it stays the
		// cheapest exact check.
		PRAGMA_DISABLE_DEPRECATION_WARNINGS
		const bool bFound = !Name.IsNone() && USpoutBPFunctionLibrary::GetSenderInfo(Name, Info);
		PRAGMA_ENABLE_DEPRECATION_WARNINGS
		return bFound && Info.bIsAlive;
	}

	bool ChooseExternalSender(FName& OutName)
	{
		check(IsInGameThread());
		TArray<FSenderStruct> Senders;
		PRAGMA_DISABLE_DEPRECATION_WARNINGS
		const bool bListed = USpoutBPFunctionLibrary::SpoutInfo(Senders);
		PRAGMA_ENABLE_DEPRECATION_WARNINGS
		if (!bListed || Senders.Num() == 0) return false;

		// Spout's "active sender" is the one most recently started or selected on this machine.
		FName Active;
		{
			FSpoutD3DContext& Context = FSpoutD3DContext::Get();
			if (FSpoutSafeSenderNames* Names = Context.GetSenderNames())
			{
				FSpoutScopeLock Lock(&Context.GetSpoutMutex());
				ANSICHAR Buffer[SpoutMaxSenderNameLen] = {};
				if (Names->GetActiveSender(Buffer, UE_ARRAY_COUNT(Buffer)))
				{
					Buffer[UE_ARRAY_COUNT(Buffer) - 1] = '\0';
					if (Buffer[0]) Active = FName(UTF8_TO_TCHAR(Buffer));
				}
			}
		}
		if (!Active.IsNone() && !IsPublishedByThisProcess(Active))
		{
			for (const FSenderStruct& Sender : Senders)
			{
				if (Sender.Name == Active)
				{
					OutName = Active;
					return true;
				}
			}
		}
		for (const FSenderStruct& Sender : Senders)
		{
			if (!IsPublishedByThisProcess(Sender.Name))
			{
				OutName = Sender.Name;
				return true;
			}
		}
		return false;
	}

	bool ClaimSenderName(FName Name, const UObject* Claimant, const UObject*& OutHolder)
	{
		check(IsInGameThread());
		OutHolder = nullptr;
		TWeakObjectPtr<const UObject>& Holder = SenderClaims().FindOrAdd(Name);
		if (Holder.IsValid() && Holder.Get() != Claimant)
		{
			OutHolder = Holder.Get();
			return false;
		}
		Holder = Claimant;
		return true;
	}

	bool IsPlaySessionRunning()
	{
		if (!GEngine)
		{
			return false;
		}
		for (const FWorldContext& Context : GEngine->GetWorldContexts())
		{
			if (Context.WorldType == EWorldType::PIE && Context.World())
			{
				return true;
			}
		}
		return false;
	}

	bool IsInLevelEditorWorld(const UObject* Object)
	{
		const UWorld* World = Object ? Object->GetWorld() : nullptr;
		return World && World->WorldType == EWorldType::Editor;
	}

	bool WasSenderNameReleasedWithin(FName Name, double Seconds)
	{
		check(IsInGameThread());
		const double* Released = SenderReleases().Find(Name);
		return Released && FPlatformTime::Seconds() - *Released < Seconds;
	}

	FName UniqueSenderNameInEditor(const UObject* Self, FName Name, const FString& Base)
	{
		UWorld* World = Self ? Self->GetWorld() : nullptr;
		if (!World || World->IsGameWorld())
		{
			return Name;
		}
		TSet<FName> Used;
		for (TActorIterator<ASpoutSenderActor> It(World); It; ++It)
		{
			if (*It != Self) Used.Add(It->SpoutName);
		}
		for (TObjectIterator<USpoutCameraSenderComponent> It; It; ++It)
		{
			// Registered ones only: a Blueprint's construction script destroys and unregisters the components it remakes.
			if (*It != Self && IsValid(*It) && It->IsRegistered() && It->GetWorld() == World) Used.Add(It->SpoutName);
		}
		if (!Name.IsNone() && !Used.Contains(Name))
		{
			return Name;
		}
		FName Candidate(*Base);
		for (int32 Index = 2; Used.Contains(Candidate); ++Index)
		{
			Candidate = FName(*FString::Printf(TEXT("%s %d"), *Base, Index));
		}
		return Candidate;
	}
	const TCHAR* PausedInEditorStatus(bool bEditorInBackground)
	{
		return bEditorInBackground
			? TEXT("Paused: Unreal is in the background, where Editor Preferences > General > Performance > Use Less CPU when in Background stops the level viewports. Turn that setting off to keep streaming while another application has the focus.")
			: TEXT("Paused: no level viewport is Realtime, so Unreal does not update the level in the editor. Turn Realtime on (Ctrl+R in the viewport) to resume.");
	}

	void ReleaseSenderName(FName Name, const UObject* Claimant)
	{
		check(IsInGameThread());
		if (const TWeakObjectPtr<const UObject>* Holder = SenderClaims().Find(Name))
		{
			if (!Holder->IsValid() || Holder->Get() == Claimant)
			{
				SenderClaims().Remove(Name);
				SenderReleases().Add(Name, FPlatformTime::Seconds());
			}
		}
	}
}
