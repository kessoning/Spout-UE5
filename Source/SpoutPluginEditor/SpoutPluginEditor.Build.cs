// Copyright (c) 2026 Giovanni Muzio (Kesson)
// SPDX-License-Identifier: MIT
// Spout plugin for Unreal Engine 5 - https://github.com/kessoning/Spout-UE5

using System.IO;
using UnrealBuildTool;

/**
 * Editor-only integration: the "Spout" category in the Place Actors panel with the Spout Sender and Spout Receiver
 * actors, their class icons, and the Media menu entries that create Spout Media Source and Spout Media Output assets.
 * Everything that runs in a game lives in the SpoutPlugin and SpoutMedia runtime modules.
 */
public class SpoutPluginEditor : ModuleRules
{
    public SpoutPluginEditor(ReadOnlyTargetRules Target) : base(Target)
    {
        PCHUsage = ModuleRules.PCHUsageMode.UseExplicitOrSharedPCHs;

        PrivateDependencyModuleNames.AddRange(new string[]
        {
            "Core",
            "CoreUObject",
            "Engine",
            "UnrealEd",
            "PlacementMode",
            "Slate",
            "SlateCore",
            "Projects",
            "SpoutPlugin",
            "SpoutMedia"
        });

        // AssetTypeCategories.h, for the Media menu category of the asset factories.
        PrivateIncludePathModuleNames.Add("AssetTools");

        // The editor tests compile only with the plugin's test marker, as in the SpoutPlugin module.
        string testsMarker = Path.Combine(ModuleDirectory, "..", "..", "SpoutTests.enable");
        bool bTests = File.Exists(testsMarker);
        if (bTests)
        {
            ExternalDependencies.Add(Path.GetFullPath(testsMarker));
        }
        PrivateDefinitions.Add("SPOUT_WITH_TESTS=" + (bTests ? "WITH_DEV_AUTOMATION_TESTS" : "0"));
    }
}
