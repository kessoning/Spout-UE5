// Copyright (c) 2025-2026 Giovanni Muzio (Kesson)
// SPDX-License-Identifier: MIT
// Spout plugin for Unreal Engine 5 - https://github.com/kessoning/Spout-UE5

/**
 * Small game-thread helpers shared by the placeable Spout Sender and Spout Receiver actors. They reuse the plugin's
 * existing context, registry and enumeration; nothing here sends or receives.
 */
#pragma once

#include "CoreMinimal.h"

class AActor;
class UObject;

namespace SpoutActorSupport
{
	/** True when this process publishes a sender of that name (an open sender stream or registry entry). */
	bool IsPublishedByThisProcess(FName Name);

	/** True when any sender of that name is advertised on this machine (any process, this one included). */
	bool IsAdvertised(FName Name);

	/**
	 * Chooses a sender published by ANOTHER process: Spout's active sender if it is external, otherwise the first
	 * external sender in the list. False when there is none (or Spout is unavailable).
	 */
	bool ChooseExternalSender(FName& OutName);


	/**
	 * Process-wide claims of sender names by the Spout Sender actors and Spout Camera Sender components (game thread).
	 * Claim fails when another live holder holds the name; claiming a name the holder already holds succeeds. Release is
	 * idempotent and only drops the holder's own claim.
	 */
	bool ClaimSenderName(FName Name, const UObject* Holder, const UObject*& OutHolder);
	void ReleaseSenderName(FName Name, const UObject* Holder);
	/**
	 * True when a holder of this game released the name less than Seconds ago. Its unregistration may still be completing,
	 * so the name can still be listed by Spout without belonging to another application.
	 */
	bool WasSenderNameReleasedWithin(FName Name, double Seconds);
	/** True while a Play In Editor or Simulate session runs (any PIE world exists). False outside the editor. */
	bool IsPlaySessionRunning();
	/**
	 * A sender name for Self (a Spout Sender actor or a Spout Camera Sender component) in its level editor's world: Name
	 * itself when no other sender actor or camera component there uses it, otherwise Base, then "Base 2", "Base 3"...
	 * Outside the level editor, Name unchanged.
	 */
	FName UniqueSenderNameInEditor(const UObject* Self, FName Name, const FString& Base);

	/** True when the actor or component is in the level editor's world: not Play, and not a Blueprint editor's preview. */
	bool IsInLevelEditorWorld(const UObject* Object);
	/**
	 * The Status of a sender or receiver in the level editor while Unreal does not update the level there: no level
	 * viewport is Realtime, or (bEditorInBackground) Unreal is in the background with Use Less CPU when in Background on.
	 */
	const TCHAR* PausedInEditorStatus(bool bEditorInBackground);
}
