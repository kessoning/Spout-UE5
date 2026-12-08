// Copyright (c) 2026 Giovanni Muzio (Kesson)
// SPDX-License-Identifier: MIT
// Spout plugin for Unreal Engine 5 - https://github.com/kessoning/Spout-UE5

using System.IO;
using UnrealBuildTool;

/**
 * Spout in Unreal's Media Framework: the Spout Media Source asset, played by a Media Player into a Media Texture, and
 * the Spout Media Output asset, captured by a Media Capture from a viewport or a render target. Both go through the
 * SpoutPlugin module's send and receive paths (Source/SpoutPlugin/Internal/SpoutMediaBridge.h), so they share its
 * limits, settings and stream list.
 */
public class SpoutMedia : ModuleRules
{
    public SpoutMedia(ReadOnlyTargetRules Target) : base(Target)
    {
        PCHUsage = ModuleRules.PCHUsageMode.UseExplicitOrSharedPCHs;
        // The automation tests compile under the same marker file as the SpoutPlugin module's tests, in the plugin's
        // root folder. Shipped plugins have no marker, so no test code is compiled.
        string testsMarker = Path.GetFullPath(Path.Combine(ModuleDirectory, "..", "..", "SpoutTests.enable"));
        bool bTests = File.Exists(testsMarker);
        if (bTests)
        {
            ExternalDependencies.Add(testsMarker);
        }
        PrivateDefinitions.Add("SPOUT_WITH_TESTS=" + (bTests ? "WITH_DEV_AUTOMATION_TESTS" : "0"));

        PublicDependencyModuleNames.AddRange(new string[]
        {
            "Core",
            "CoreUObject",
            "Engine",
            // The base classes of the two assets: UBaseMediaSource and UMediaOutput / UMediaCapture.
            "MediaAssets",
            "MediaIOCore",
            // FSpoutSendOptions and the receive enums appear in the assets' properties.
            "SpoutPlugin"
        });

        PrivateDependencyModuleNames.AddRange(new string[]
        {
            "Media",
            "MediaUtils",
            "RenderCore",
            "RHI"
        });
    }
}
