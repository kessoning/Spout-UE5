// Copyright (c) 2026 Giovanni Muzio (Kesson)
// SPDX-License-Identifier: MIT
// Spout plugin for Unreal Engine 5 - https://github.com/kessoning/Spout-UE5

#include "Misc/AutomationTest.h"
#if SPOUT_WITH_TESTS
#include "IPlacementModeModule.h"
#include "SpoutReceiverActor.h"
#include "SpoutSenderActor.h"
#include "SpoutEditorPauseCause.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSpoutEditorPauseCauseTest, "SpoutPlugin.EditorStreams.PauseCauseBackgroundOrRealtime",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FSpoutEditorPauseCauseTest::RunTest(const FString&)
{
	// Observe(bInBackground, bLevelTicks) answers: is the level paused now because Unreal is in the background with
	// Use Less CPU when in Background on? In that state every viewport reports "not Realtime", so the answer comes
	// from the last check made in the foreground.
	{
		FSpoutEditorPauseCause Cause;
		TestFalse(TEXT("foreground, level ticking: no pause"), Cause.Observe(false, true));
		TestTrue(TEXT("then in the background and stopped: the background setting is the cause"), Cause.Observe(true, false));
		TestTrue(TEXT("and it stays the cause while in the background"), Cause.Observe(true, false));
		TestFalse(TEXT("back in the foreground, ticking again: no pause"), Cause.Observe(false, true));
	}
	{
		FSpoutEditorPauseCause Cause;
		TestFalse(TEXT("foreground, Realtime off: a pause, but not from the background"), Cause.Observe(false, false));
		TestFalse(TEXT("then in the background: Realtime is still the cause"), Cause.Observe(true, false));
		TestFalse(TEXT("foreground again with Realtime on: no pause"), Cause.Observe(false, true));
		TestTrue(TEXT("and the next time in the background, the setting is the cause"), Cause.Observe(true, false));
	}
	{
		FSpoutEditorPauseCause Cause;
		TestTrue(TEXT("an editor started in the background: the setting is the cause (viewports are Realtime by default)"), Cause.Observe(true, false));
	}
	{
		FSpoutEditorPauseCause Cause;
		TestFalse(TEXT("in the background but the level ticks (an engine that keeps the viewports Realtime): no pause"), Cause.Observe(true, true));
		TestFalse(TEXT("the setting off, no focus, Realtime off: Realtime is the cause"), Cause.Observe(false, false));
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSpoutActorsPlacementCategory, "SpoutPlugin.Actors.PlaceActorsCategory",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FSpoutActorsPlacementCategory::RunTest(const FString&)
{
	if (!IPlacementModeModule::IsAvailable())
	{
		AddError(TEXT("the Place Actors module is not loaded"));
		return false;
	}
	IPlacementModeModule& Placement = IPlacementModeModule::Get();
	const FPlacementCategoryInfo* Info = Placement.GetRegisteredPlacementCategory(TEXT("Spout"));
	TestNotNull(TEXT("a 'Spout' category is registered"), Info);
	if (Info) TestEqual(TEXT("its name"), Info->DisplayName.ToString(), FString(TEXT("Spout")));
	TArray<TSharedPtr<FPlaceableItem>> Items;
	Placement.GetItemsForCategory(TEXT("Spout"), Items);
	bool bSender = false, bReceiver = false;
	for (const TSharedPtr<FPlaceableItem>& Item : Items)
	{
		if (!Item.IsValid()) continue;
		const FString Path = Item->AssetData.GetObjectPathString();
		bSender |= Path == ASpoutSenderActor::StaticClass()->GetPathName();
		bReceiver |= Path == ASpoutReceiverActor::StaticClass()->GetPathName();
	}
	TestTrue(TEXT("Spout Sender is in the category"), bSender);
	TestTrue(TEXT("Spout Receiver is in the category"), bReceiver);
	return true;
}
#endif
