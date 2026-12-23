# Spout Texture Sharing for Unreal Engine 5

![Fab: coming soon](https://img.shields.io/badge/Fab-coming%20soon-lightgrey)
[![GitHub Releases: v1.1.0](https://img.shields.io/badge/GitHub%20Releases-v1.1.0-2ea44f)](https://github.com/kessoning/Spout-UE5/releases/latest)
![Unreal Engine 5.3 to 5.9](https://img.shields.io/badge/Unreal%20Engine-5.3%20to%205.9-313131)
![Windows 64-bit, DirectX 12](https://img.shields.io/badge/Windows%2064--bit-DirectX%2012-0078D6)
![License: MIT](https://img.shields.io/badge/License-MIT-green)

[![Ko-fi](https://img.shields.io/badge/Ko--fi-Support%20this%20project-FF5E5B?logo=kofi&logoColor=white)](https://ko-fi.com/kesson)
[![Patreon](https://img.shields.io/badge/Patreon-Support%20development-FF424D?logo=patreon&logoColor=white)](https://www.patreon.com/c/kesson_lab)

Hi, I'm Kesson, a new media artist and creative technologist. I built this plugin because my own work needed Unreal Engine to exchange live images with tools like TouchDesigner, and I found few practical, up-to-date ways to do that with Unreal's DirectX 12 renderer. It began as a fork of [zuyi53/Spout-UE5](https://github.com/zuyi53/Spout-UE5), an existing open-source Spout plugin, and grew from there. I share it freely because I believe creative technology should be accessible, and that tools like this get better when people build on them together.

The plugin shares live GPU textures between Unreal Engine and other Windows applications through [Spout](https://spout.zeal.co/), with no disk or network transfer: send Unreal's game view or any render target out, and bring other applications' streams in.

**Version 2.0.0-rc.2 (release candidate)** · Unreal Engine 5.3 to 5.9 · Windows 64-bit · DirectX 12 · MIT License

In Unreal the plugin appears as **Spout Plugin** (module `SpoutPlugin`, category Rendering).

## Features

- **Drag-and-drop actors:** a Spout Sender and a Spout Receiver in the Place Actors panel. No Blueprint needed.
- **Send** the game view, with or without the editor around it in Play In Editor, any render target, or a camera's view.
- **Output options:** opaque or inverted alpha, 8-bit or 16-bit float, the viewport's colours or linear values, a size, a flip and a frame-rate cap, per sender.
- **Receive** into a texture, your own material, a render target, or the receiver actor's built-in screen.
- **Stream while you edit:** the actors can also send and receive while the level is edited, without Play.
- **Media Framework:** a Spout Media Source plays a sender in a Media Player and its Media Texture, and a Spout Media Output publishes a viewport or a render target through Media Capture.
- **Project Settings page** (Plugins > Spout) for the startup policy, the default sender name and the stream limits.
- **Frame data and frame sync:** a text published with each frame (or a camera sender's view, as JSON), and receivers that take each frame as soon as the sender signals it.
- **Colour control:** a per-receiver Color Space setting (Auto, sRGB, Linear), including exact decoding of Unreal viewport streams, and a per-receiver Alpha setting (Use, Ignore, Invert).
- **Formats:** BGRA8, RGBA8, RGB10A2 and RGBA16F.
- **GPU to GPU:** the plugin bridges Unreal's DirectX 12 renderer and Spout's DirectX 11 shared textures.
- **Blueprint nodes and a C++ API**, with example content and a full user manual (PDF) in every download.

## What's new in 2.0

Camera, alpha and colour, per-frame data and frame sync, and a cleanup of settings that only kept old behaviour available. Saved Blueprints and assets keep working, and every new option starts at a value that sends exactly what 1.1.0 sent, except one: a Spout Sender placed from now on starts with opaque alpha for viewport and camera sources. [Moving from 1.x](#moving-from-1x) below says what to check.

- **Frame data:** **Set Spout Frame Data** publishes a text with a sender's frames (a frame number, a cue, camera values as JSON) and **Get Spout Frame Data** reads it, from Unreal or from any application that uses the Spout SDK's memory buffer.
- **Frame sync:** **Signal Frame Sync** in a sender's output options signals each published frame, and **Set Spout Receiver Wait For Sender Sync** makes a receiver take each frame as soon as it is signalled. Compatible with the Spout SDK's `SetFrameSync` and `WaitFrameSync`.
- **Output options for senders:** the Spout Sender actor's new **Output** section, and the new **Spout Sender With Options** node, choose how frames are published: **Alpha** (Unchanged, Opaque, Invert, Premultiply, Auto), **Publish As** (Same As Source, 8-bit, 16-bit Float), **Color** (Auto, sRGB to match the viewport, Linear), **Output Size** (a percentage or a fixed size, with a filtered reduction), **Flip Vertically** and **Max Frame Rate**. With the defaults nothing extra runs; any other value adds one GPU pass per published frame.
- **Opaque by default for new senders:** a standard scene writes alpha 0, which many applications show as transparent. A Spout Sender placed from now on starts with Alpha Auto (opaque for viewport and camera sources). Existing senders and the Spout Sender node are unchanged.
- **The viewport's colours in any application:** a 16-bit float or 10-bit render target published as 8-bit, or with Color sRGB, carries the values the viewport shows, so it no longer looks too dark elsewhere. 8-bit also suits applications that take 8-bit streams only.
- **Camera sender:** Send From **Camera** on the Spout Sender actor, or a **Spout Camera Sender** component on a camera, sends that camera's view: it follows a Cine Camera's lens, filmback, focus and post-process settings, at the resolution you choose, with Show Only and Hidden actor lists. It renders the scene once more.
- **Paused** on the Spout Sender actor (and the camera component) keeps the name published while sending nothing: receivers keep the last frame.
- **Alpha on receive:** the receive nodes and the Spout Receiver actor take **Alpha** (Use, Ignore, Invert).
- **Media Framework:** a **Spout Media Source** asset plays a sender in a Media Player, so it shows on a Media Texture, and a **Spout Media Output** asset publishes a viewport or a render target through Media Capture (Create Media Capture, then Capture Active Scene Viewport or Capture Texture Render Target 2D). See [Media Framework](https://github.com/kessoning/Spout-UE5/blob/main/Docs/MEDIA_FRAMEWORK.md).
- **Camera data:** **Publish Camera Data** on a camera sender sends, with every frame, the view it was rendered with (location, rotation, field of view, projection, frame number, time and timecode) as JSON. **Get Spout Camera Data** reads it in another Unreal game; other applications read the JSON from the sender's frame data.
- **Deprecated:** **Spout Info**, **Get Sender Info** and **Get Max Senders** still work but show a warning when a Blueprint that uses them is compiled. Use **List Spout Senders** and **Get Max Spout Senders** instead.
- **Removed:** the D3D11-on-12 fallback path and its setting `r.Spout.SharedSlotInterop` (every stream uses the shared-slot path, the default since 1.0.0), the experimental new-frame wait of the synchronous receive (four console variables, off by default), and the settings that only kept old behaviour available. See [Moving from 1.x](#moving-from-1x).

### Moving from 1.x

- Install over the previous version and rebuild the project. No asset or Blueprint needs to change.
- If a project or configuration file sets a removed console variable, delete the line. The engine reports the
  unknown variable and ignores it, and the plugin behaves as with that variable's 1.x default. The removed variables
  are `r.Spout.SharedSlotInterop`, the `r.Spout.Dev.*` switches, `r.Spout.FrameWaitMs`, `r.Spout.FrameWaitBudgetMs`,
  `r.Spout.FrameWaitPollUs` and `r.Spout.FrameCountRecheck`.
- C++ code that names `ESpoutReceiveMode::AsyncBeta` must use `ESpoutReceiveMode::Async`. Blueprints and saved
  values need nothing: a core redirect loads the old value as the new one.
- Deprecated functions still compile and work, with a warning that names the replacement.
- A Blueprint class derived from the Spout function library (`USpoutBPFunctionLibrary`) must be reparented to
  Blueprint Function Library. Function libraries are not meant to be subclassed, and no example did so.
- The plugin's content moved into two folders: `Materials` (the materials the plugin uses) and `Examples` (the example
  Blueprints and their render targets). Three examples were renamed: `BP_SpoutSenderExample_` is
  `BP_SpoutSenderExample`, `RT_SpoutSenderTest_` is `RT_SpoutSenderExample` and `RT_SpoutReceiverTest` is
  `RT_SpoutReceiverExample`. Levels, Blueprints and material instances saved with 1.x find them through core
  redirects; resave them to store the new paths. Object paths written as text in C++ or configuration files should be
  updated, because the redirects do not cover the three renamed assets there.

## What's new in 1.1.0

Editor workflow, clearer answers when a receiver stays black, and lighter streams. No Blueprint node, actor setting or asset was removed or renamed, and the new editor features stay off until you turn them on.

- **Stream while you edit the level:** turn on **Send In Editor** (Spout Sender actor) or **Receive In Editor** (Spout Receiver actor), and set Edit > Project Settings > Plugins > Spout > **Startup Policy** to **Editor and Play**. In the editor, Game Viewport Only sends the active level viewport, Game Viewport (Whole Window) the level editor window, and a render target is sent as during Play. When you press Play, Play's copy of the actor takes over and the editor's stream continues when Play ends. The level viewport must be Realtime (Ctrl+R); otherwise Unreal does not update the level, and the actors say they are paused. They also pause while Unreal is in the background with Unreal's default **Use Less CPU when in Background** on (Editor Preferences > General > Performance); the Status names that setting.
- **A settings page:** Project Settings > Plugins > Spout holds the startup policy, the name new Spout Sender actors get, the access wait and the stream and memory limits. A console variable set elsewhere (an ini file, the command line, the console) still takes precedence.
- **Find senders:** **List Spout Senders** returns every running sender with its size, format, application and whether it runs on Unreal's graphics card. **Get Max Spout Senders** is a pure node. The receiver actor's **Choose Running Sender** shows each sender's size and format.
- **Why is my receiver black?** **Get Spout Receiver Session Info** gives the outcome of the last receive and the setting to change. Two cases are now reported and logged: a fifth consumer of one stream within a frame (the per-stream limit, which the settings page can raise) and a sender on another graphics card (the warning names both GPUs, once per sender).
- **The examples connect out of the box:** the receiver example receives `UESpout_Test_Example`, the example sender's name, through an editable **Spout Name**; it shows the stream unlit, so the level's lights no longer change it; and its output render target is optional and empty, so it logs no format warning. A placed receiver example that received a sender called `Spout` needs its Spout Name set to `Spout`.
- **Ending Play In Editor closes only that Play session's streams.** Streams used from the editor keep running.
- **Lighter** (measured on one desktop, UE 5.8): the first Spout call takes about 33-36 ms instead of 48 ms; a 4K receiver reserves six frames of the memory budget instead of ten; with four senders, the end-of-frame work for asynchronous sends takes about 0.5 ms instead of 1.3 ms; and a viewport sender's own textures are released when its last sender closes.
- **Spout SDK 2.007.018**, the official release. The SDK header sets the plugin never used are no longer bundled.
- Shipping builds no longer contain the development switches; the retired `r.Spout.AsyncReceive` was removed.

## What's new in 1.0.1

A maintenance release: fixes and Unreal Engine 5.9, with nothing you rely on changed.

- **Unreal Engine 5.9** is supported, with a precompiled download of its own.
- **Two Game Viewport Only senders started at different times both keep sending.** Before, the first one stopped as soon as the second one started.
- **No warning when Async Receive meets a 10-bit or float sender**, such as another Unreal's viewport. Async Receive takes 8-bit senders; other streams are received synchronously, as before, and the log now says so as information. The Spout Receiver actor's Applied Settings shows the receive path in use.
- **Lighter builds of your project:** the plugin's own test suite is no longer compiled into your editor, and building the plugin no longer reads and hashes every one of its files.
- **The bundled Spout SDK is identified:** it is the official Spout2 2.007.017 release, byte for byte (see [third-party notices](THIRD_PARTY_NOTICES.md)).

## What's new in 1.0.0

1.0.0 is the first major release. Compared with the 0.0.x builds:

- Drag-and-drop **Spout Sender** and **Spout Receiver** actors.
- **Game Viewport Only**, the new default sender source.
- **Asynchronous sending and receiving** by default, so Unreal's render thread does not wait for the copies.
- **A new interop path**, with a time limit on every wait.
- **Correct colours for Unreal viewport streams** received with Color Space sRGB.
- **Fixes:** no crash when resizing a window while sending the viewport; the Spout Demo Receiver and other OpenGL receivers now accept streams from 8-bit sRGB render targets; Close Receiver never destroys a texture or material it did not create.
- **Automated release qualification** on every supported engine version, and the user manual.

**Upgrading from 0.0.x or a test build:**

- Spout Sender nodes left on Game Viewport switch to Game Viewport Only when their Blueprint loads. To keep sending the whole window, select Game Viewport (Whole Window) again and save.
- Receive nodes whose Async Receive box was left unchecked turn it on.

The full list is in the [changelog](https://github.com/kessoning/Spout-UE5/blob/main/CHANGELOG.md).

## Status and testing

2.0.0-rc.2 is the second release candidate: it is published for testing before 2.0 is declared stable. It makes projects with several senders run more smoothly and changes nothing else. It passed the full automated test suite on every supported engine version (UE 5.3 to 5.9), and a test project was built, played and packaged from each download, on a desktop with an NVIDIA GeForce RTX 4090. The first release candidate, 2.0.0-rc.1, was checked with the full automated test suite on every supported engine version (UE 5.3 to 5.9), on a laptop with an NVIDIA GeForce RTX 5080, and its release archives and Fab edition went through the release checks described in [Release readiness](Docs/RELEASE_READINESS.md), including a performance comparison with 1.1.0 and projects saved with 1.1.0 opened on 2.0.0-rc.1. 1.1.0 passed its release checks: the full automated test suite on every supported engine version (UE 5.3 to 5.9), the release archives built and audited, a test project built from each download, and projects saved with 1.0.x opened and run unchanged. Its downloads were rebuilt on 2026-11-30 with two small changes, for UE 5.6 to 5.9 (see the [changelog](https://github.com/kessoning/Spout-UE5/blob/main/CHANGELOG.md)); the full automated test suite passed with those changes on these four versions. 1.0.1 passed the full automated test suite on every supported engine version. 1.0.0 was tested on every supported engine version, with automated tests and packaged Development and Shipping test games. The two newest additions (the actors and Game Viewport Only) received focused checks. Testing used Spout's own demo applications and an independent native test sender on NVIDIA GPUs.

Not covered by the automated release tests:

- other GPU vendors and multi-GPU machines;
- driver resets;
- external applications such as TouchDesigner, Resolume or OBS;
- installation into the engine's own plugin folder, which is how Fab installs plugins.

Test the plugin with your own engine version, hardware and applications before relying on it for production or a live show. The details are in [Release readiness](Docs/RELEASE_READINESS.md) and [Limitations](Docs/LIMITATIONS.md).

## Download

The plugin is free.

| Option | Best for | Where |
|---|---|---|
| **Fab** | Installing from the marketplace into your engine | Coming soon: the listing is awaiting Fab's review. Its link will be added here once it is live. |
| **GitHub Releases** | Free precompiled ZIPs for UE 5.3 to 5.9, one per engine version | [Latest release](https://github.com/kessoning/Spout-UE5/releases/latest) |
| **Source** | Custom builds and modifications | https://github.com/kessoning/Spout-UE5 |

A precompiled ZIP only works with the engine version it was built for. Download the one that matches your Unreal Engine version exactly (for example `SpoutPlugin_2.0.0-rc.2_UE5.7_Win64.zip` for UE 5.7).

## Installation

### Requirements

- Windows 64-bit, Unreal Engine 5.3 to 5.9, and the **DirectX 12** RHI. The plugin does not start on any other RHI and logs `SpoutPlugin requires DX12 RHI; interop disabled for this session.`
- Both applications sharing a stream must run on the same GPU.
- The engine's **Media IO Framework** plugin (it also enables OpenColorIO). Unreal enables it together with Spout; both ship with the engine.
- To build from source or package a game: Visual Studio 2022 with the *Game development with C++* workload, its MSVC toolchain and a Windows SDK supported by your engine version. On UE 5.3 and 5.4 use MSVC 14.38 or older: the engine's own headers do not compile with 14.40 and later (see [Troubleshooting](https://github.com/kessoning/Spout-UE5/blob/main/Docs/TROUBLESHOOTING.md#plugin-does-not-compile)). Opening a project with the precompiled plugin in a matching editor needs no compiler.

### Precompiled ZIP

1. Extract the `SpoutPlugin` folder into your project's `Plugins` folder (`MyProject/Plugins/SpoutPlugin`).
2. Check that `Plugins/SpoutPlugin/Binaries/Win64/Spout.dll` is there (see [`Spout.dll`](#spoutdll) below).
3. Set Edit > Project Settings > Platforms > Windows > Default RHI to **DirectX 12**, then restart the editor.
4. Open the project. A plugin in the project's `Plugins` folder is enabled by default (Edit > Plugins, search "Spout"). If Unreal offers to rebuild the plugin, the ZIP does not match your engine version.

### Fab

Once the Fab listing is live: install the plugin to your engine version from Fab, then enable **Spout Plugin** in Edit > Plugins and set the project to DirectX 12 as above. Fab builds the plugin from the same source.

### Build from source

1. Use a C++ project. For a Blueprint-only project, first add a C++ class (Tools > New C++ Class).
2. Copy or clone the repository into `MyProject/Plugins/SpoutPlugin`.
3. Set the project to DirectX 12, generate Visual Studio project files from the `.uproject`, and build.

`Spout.dll` is staged automatically; do not copy it by hand.

### Packaging a game

Packaging a game that uses the plugin requires the Visual Studio setup above: the plugin is compiled into the game executable from its `Source` folder.

**Blueprint-only projects:** with the plugin in the project's `Plugins` folder, a UE 5.8 packaged game built during release testing did not contain the plugin, and it reported at startup that module `SpoutPlugin` could not be found. Add a C++ class to the project (Tools > New C++ Class) and package again. Enabling the plugin in the `.uproject` does not help. The packaged game must also run on DirectX 12.

### `Spout.dll`

The bundled `Spout.dll` is staged automatically, and its location depends on the layout: the source (`Source/ThirdParty/Spout/lib/amd64`), raw `RunUAT BuildPlugin` output, a release ZIP, a project install (`Plugins/SpoutPlugin/Binaries/Win64`) or a packaged game (beside the game executable). At startup the plugin logs the file it loaded (`Loaded Spout.dll from '<path>'`). If the plugin does not load, the full table is in [Packaging and distribution](https://github.com/kessoning/Spout-UE5/blob/main/Docs/PACKAGING_AND_DISTRIBUTION.md#spoutdll-staging) and the fixes are under Troubleshooting in the [user manual](Docs/Manual/SpoutPlugin_User_Manual.pdf).

## Quick start

### Drag-and-drop actors

1. Open **Place Actors** (Window > Place Actors) and choose the **Spout** category. If the panel is short, it is under **More**; searching "Spout" also finds both actors.
2. Drag **Spout Sender** and/or **Spout Receiver** into the level and press **Play**. By default nothing streams outside Play.
3. Adjust them in the **Details** panel (category Spout).
4. Optional: to stream while you edit the level, set Edit > Project Settings > Plugins > Spout > **Startup Policy** to **Editor and Play**, and turn on **Send In Editor** or **Receive In Editor** on the actor. The level viewport must be Realtime (Ctrl+R). Editor streams also pause while Unreal is in the background, unless you turn off Editor Preferences > General > Performance > **Use Less CPU when in Background**; the actor's Status says which of the two applies.

- **Spout Sender** sends Game Viewport Only by default, under a unique name per placement (`UE Spout Sender`, `UE Spout Sender 2`, and so on). It never takes over a name another sender already publishes.
- **Spout Receiver** with an empty **Sender Name** connects to a sender from another application and stays with it, holding the last frame if the sender stops. Type a name, or use **Choose Running Sender**, to receive a specific sender. For a stream coming from an Unreal viewport, set **Color Space** to **sRGB**.
- The receiver's screen is an unlit surface in the level, so the level's exposure and tone mapping still affect what you see. For exact colours, use its Output Render Target.

### Blueprints

- **Send:** call **Spout Sender** on Tick or a timer, with a **Spout Name** and a **Send Texture From** source. **Close Sender** stops it.
- **Receive:** create a Dynamic Material Instance once, then call **Spout Receiver With Material** on Tick with the same Spout Name. It returns the received texture and binds it to the texture parameter you name (for example `SpoutTexture`). **Close Receiver** ends the stream.
- **Status and discovery:** **List Spout Senders**, **Get Spout Receiver Session Info**, **Get Spout Stream Status** and **Get Spout Runtime Status** (and the older **Spout Info** and **Get Sender Info**).

The example Blueprints `BP_SpoutSenderExample` and `BP_SpoutReceiverExample` are in the plugin's `Examples` folder (enable Show Plugin Content in the Content Browser). Placed in a level, they connect to each other in Play: both use the name `UESpout_Test_Example`. Every node, and C++ use, is described in the [Blueprint API reference](Docs/BLUEPRINT_API.md) and the [user manual](Docs/Manual/SpoutPlugin_User_Manual.pdf).

## Documentation

Shipped with the plugin:

- [User manual (PDF)](Docs/Manual/SpoutPlugin_User_Manual.pdf): everything below in one document, including the C++ API reference.
- [Blueprint API reference](Docs/BLUEPRINT_API.md).
- [Limitations](Docs/LIMITATIONS.md): platform, interop, formats and colour, operational limits, performance.
- [Release readiness](Docs/RELEASE_READINESS.md): how this release was tested, and what was not covered.

In the repository: [Installation](https://github.com/kessoning/Spout-UE5/blob/main/Docs/INSTALLATION.md), [Quick start](https://github.com/kessoning/Spout-UE5/blob/main/Docs/QUICK_START.md), [Sender](https://github.com/kessoning/Spout-UE5/blob/main/Docs/SENDER.md), [Receiver](https://github.com/kessoning/Spout-UE5/blob/main/Docs/RECEIVER.md), [Render targets and formats](https://github.com/kessoning/Spout-UE5/blob/main/Docs/RENDER_TARGETS_AND_FORMATS.md), [SceneCapture2D](https://github.com/kessoning/Spout-UE5/blob/main/Docs/SCENECAPTURE2D.md), [Media Framework](https://github.com/kessoning/Spout-UE5/blob/main/Docs/MEDIA_FRAMEWORK.md), [Packaging and distribution](https://github.com/kessoning/Spout-UE5/blob/main/Docs/PACKAGING_AND_DISTRIBUTION.md) (including building and validating releases), [Troubleshooting](https://github.com/kessoning/Spout-UE5/blob/main/Docs/TROUBLESHOOTING.md), [C++ API](https://github.com/kessoning/Spout-UE5/blob/main/Docs/CPP_API.md) and the [changelog](https://github.com/kessoning/Spout-UE5/blob/main/CHANGELOG.md).

## Support

Bug reports and questions are welcome through the GitHub repository. If the plugin is useful to you and you would like to support its development, you can. It is entirely optional; the plugin is and stays free.

- Patreon (ongoing support and development updates): https://www.patreon.com/c/kesson_lab
- Ko-fi (one-time donation): https://ko-fi.com/kesson

If you build something with the plugin and would like to share it, get in touch: a showcase section may follow.

## Credits and license

- **License:** MIT License, see [LICENSE](LICENSE). You may use, modify and redistribute the plugin, including commercially. Every copy or substantial portion must keep the copyright and license notices in `LICENSE`, and redistributions of the bundled Spout SDK must keep its BSD notice from [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md). Crediting this project is appreciated but not required.
- **Original work:** based on [zuyi53/Spout-UE5](https://github.com/zuyi53/Spout-UE5) by RockmanZuyi, whose copyright is preserved in the license. Developed and maintained by Giovanni Muzio (Kesson).
- **Spout:** the bundled Spout2 SDK (headers, `Spout.dll`, `Spout.lib`) is by Lynn Jarvis, under the BSD 2-Clause license. Both license files ship in every release archive.
- **Development tools:** parts of the plugin were refined with AI-assisted tools, used for debugging, refactoring and documentation. The overall architecture, the implementation and most of the code are the author's.
