// Copyright (c) 2025-2026 Giovanni Muzio (Kesson)
// SPDX-License-Identifier: MIT
// Spout plugin for Unreal Engine 5 - https://github.com/kessoning/Spout-UE5

/* ============================================================
   SpoutPlugin Docs — content data
   Source of truth: SpoutPlugin.uplugin (version) + Docs/USER_MANUAL_SOURCE.md and the pages it includes
   (QUICK_START, INSTALLATION, SENDER, RECEIVER, BLUEPRINT_API, LIMITATIONS, TROUBLESHOOTING, ...).
   The version below must match the plugin descriptor; Scripts/Validate-Documentation.ps1
   fails the release when it does not.
   ============================================================ */
window.SPOUT = {};

SPOUT.facts = {
  version: "2.0.0",
  engine: "UE 5.3 - 5.9",
  module: "SpoutPlugin, SpoutPluginShaders, SpoutMedia (Runtime) · SpoutPluginEditor (Editor)",
  platform: "Windows 64-bit, DirectX 12",
  date: "2026-12-29"
};

/* ---- Sidebar navigation groups ---- */
SPOUT.nav = [
  { group: "Overview", items: [
    { id: "hero", num: "", label: "SpoutPlugin" },
    { id: "what", num: "01", label: "What It Is" },
    { id: "requirements", num: "02", label: "Requirements" },
    { id: "install", num: "03", label: "Installation & Setup" }
  ]},
  { group: "Quick Start", items: [
    { id: "qs-actors", num: "04", label: "Drag-and-Drop Actors" },
    { id: "qs-viewport", num: "05", label: "Send the Game Viewport" },
    { id: "qs-rendertarget", num: "06", label: "Send a Render Target" },
    { id: "qs-receive", num: "07", label: "Receive a Stream" }
  ]},
  { group: "Workflows", items: [
    { id: "sender", num: "08", label: "Sender Workflow" },
    { id: "output", num: "09", label: "Output Options" },
    { id: "camera", num: "10", label: "Camera Sender" },
    { id: "receiver", num: "11", label: "Receiver Workflow" },
    { id: "editor", num: "12", label: "Editor Streams & Settings" },
    { id: "scenecapture", num: "13", label: "SceneCapture2D & RT" },
    { id: "materials", num: "14", label: "Materials" },
    { id: "media", num: "15", label: "Media Framework" }
  ]},
  { group: "Reference", items: [
    { id: "api", num: "16", label: "Blueprint API" },
    { id: "actors", num: "17", label: "Actors & Component" },
    { id: "examples", num: "18", label: "Example Content" },
    { id: "packaging", num: "19", label: "Packaging" },
    { id: "performance", num: "20", label: "Performance" },
    { id: "limitations", num: "21", label: "Limitations" },
    { id: "troubleshooting", num: "22", label: "Troubleshooting" },
    { id: "bestpractices", num: "23", label: "Best Practices" },
    { id: "appendix", num: "24", label: "Appendix & Glossary" }
  ]}
];

/* ---- Screenshot figures (filenames and contents from Docs/SCREENSHOT_CHECKLIST.md) ---- */
SPOUT.figures = {
  "SP-001": { file: "SP-001_plugin-enabled.png", title: "Plugin enabled in the Plugins browser", desc: "Edit > Plugins with \"Spout\" searched: the Spout Plugin tile, its ticked enabled checkbox, the Rendering category and the version number." },
  "SP-002": { file: "SP-002_rhi-directx12.png", title: "Default RHI set to DirectX 12", desc: "Project Settings > Platforms > Windows: the Default RHI dropdown set to DirectX 12." },
  "SP-003": { file: "SP-003_plugin-folder.png", title: "SpoutPlugin folder inside the project's Plugins", desc: "File Explorer at MyProject/Plugins/SpoutPlugin/ showing Binaries, Config, Content, Docs, Resources, Shaders, Source and SpoutPlugin.uplugin; the Spout SDK is under Source/ThirdParty." },
  "SP-004": { file: "SP-004_spout-dll-binaries.png", title: "Spout.dll staged in Binaries/Win64", desc: "File Explorer at Plugins/SpoutPlugin/Binaries/Win64/ with both Spout.dll and UnrealEditor-SpoutPlugin.dll visible." },
  "SP-005": { file: "SP-005_sender-viewport-graph.png", title: "Blueprint: sending the game viewport every frame", desc: "Event Tick -> Spout Sender. Spout Name = UnrealViewport, Send Texture From = Game Viewport Only (the default), Texture Render Target 2D empty. Pin text legible." },
  "SP-006": { file: "SP-006_sender-rendertarget-graph.png", title: "Blueprint: sending a TextureRenderTarget2D", desc: "Event Tick -> Spout Sender. Send Texture From = TextureRenderTarget2D; the render target reference and Spout Name visible." },
  "SP-007": { file: "SP-007_scenecapture-source.png", title: "SceneCapture2D Capture Source set correctly", desc: "SceneCapture2D Details > Capture Source dropdown showing 'Final Color (HDR) in Linear Working Color Space'. The highest-priority figure: the wrong Capture Source is the most common black-output cause." },
  "SP-008": { file: "SP-008_rendertarget-settings.png", title: "TextureRenderTarget2D asset settings", desc: "Render target asset settings: Render Target Format (RGBA8 sRGB) and Size X / Size Y." },
  "SP-009": { file: "SP-009_receiver-graph.png", title: "Blueprint: receiving a stream and using the outputs", desc: "Event Tick -> Spout Receiver with advanced pins expanded; Out Mat, Out Texture and the return bool wired (Branch on return, Out Mat into Set Material). Pin names legible." },
  "SP-010": { file: "SP-010_material-texture-parameter.png", title: "Material with a Texture Parameter for receiver output", desc: "M_SpoutMaterial (or your own) with the Texture Parameter selected; its Parameter Name (default SpoutTexture) readable and connected to Base Color / Emissive." },
  "SP-011": { file: "SP-011_external-app-receiving.png", title: "External application receiving the Unreal stream", desc: "TouchDesigner (or another receiver) Spout In TOP showing the live Unreal image, with the Unreal sender name visible in the dropdown." },
  "SP-012": { file: "SP-012_spout-info-debug.png", title: "Listing the running senders", desc: "A graph calling Spout Info and printing the array (name, width, height), or the on-screen / log output listing senders." },
  "SP-013": { file: "SP-013_log-loaded.png", title: "Output Log confirming the plugin loaded", desc: "Output Log filtered to LogSpoutPlugin showing \"Spout Plugin Loaded\" and \"Spout interop initialized: shared-slot path.\"" },
  "SP-014": { file: "SP-014_log-dll-missing.png", title: "Output Log showing a missing Spout.dll error", desc: "The Spout.dll-not-found startup error naming the checked paths. Include only if cleanly reproducible.", optional: true },
  "SP-015": { file: "SP-015_cvar-console.png", title: "Setting r.Spout.GPUReceiver from the console", desc: "Editor console showing r.Spout.GPUReceiver and its current value, plus an example of setting it to 0 or 1." },
  "SP-016": { file: "SP-016_example-content.png", title: "The plugin example content folder", desc: "Content Browser (Show Plugin Content enabled) at SpoutPlugin Content, showing the Examples folder (BP_SpoutSenderExample, BP_SpoutReceiverExample, RT_SpoutSenderExample, RT_SpoutReceiverExample) and the Materials folder (M_SpoutMaterial, M_SpoutDisplayUnlit, T_SpoutDisplayDefault)." },
  "SP-017": { file: "SP-017_add-sender-node.png", title: "Adding the Spout Sender node", desc: "Blueprint context menu (right-click) with \"Spout Sender\" searched, showing the node under the Spout category before placing." },
  "SP-018": { file: "SP-018_timer-setup.png", title: "Driving the sender on a timer", desc: "Set Timer by Event (or by Function Name) calling the function that runs Spout Sender; Time = 0.033, Looping = true; the bound event or function name visible." }
};

/* ---- Advised capture spec per figure (aspect ratio + resolution) ---- */
SPOUT.figureSpecs = {
  "SP-001": { ar: "16:9",  res: "1920 × 1080", note: "full editor window" },
  "SP-002": { ar: "16:9",  res: "1920 × 1080", note: "full editor window" },
  "SP-003": { ar: "16:10", res: "1600 × 1000", note: "File Explorer window" },
  "SP-004": { ar: "16:10", res: "1600 × 1000", note: "File Explorer window" },
  "SP-005": { ar: "16:9",  res: "2560 × 1440", note: "zoom for legible pins" },
  "SP-006": { ar: "16:9",  res: "2560 × 1440", note: "zoom for legible pins" },
  "SP-007": { ar: "4:3",   res: "1280 × 960",  note: "Details panel + dropdown" },
  "SP-008": { ar: "4:3",   res: "1280 × 960",  note: "asset editor closeup" },
  "SP-009": { ar: "16:9",  res: "2560 × 1440", note: "zoom for legible pins" },
  "SP-010": { ar: "16:9",  res: "1920 × 1080", note: "material editor" },
  "SP-011": { ar: "16:9",  res: "1920 × 1080", note: "external app window" },
  "SP-012": { ar: "16:9",  res: "1920 × 1080", note: "graph or on-screen output" },
  "SP-013": { ar: "21:9",  res: "1920 × 820",  note: "Output Log — wide & short" },
  "SP-014": { ar: "21:9",  res: "1920 × 820",  note: "Output Log — wide & short" },
  "SP-015": { ar: "16:9",  res: "1920 × 1080", note: "console during PIE" },
  "SP-016": { ar: "16:9",  res: "1920 × 1080", note: "Content Browser" },
  "SP-017": { ar: "4:3",   res: "1280 × 960",  note: "node search popup" },
  "SP-018": { ar: "16:9",  res: "1920 × 1080", note: "graph closeup" }
};

/* image folder the placeholders resolve against */
SPOUT.imageBase = "public/docs/spout/screenshots/";

/* ---- Blueprint API nodes (Docs/BLUEPRINT_API.md) ---- */
SPOUT.api = [
  {
    name: "Spout Sender", cat: "sender", ret: "bool",
    sig: "bool SpoutSender(FName SpoutName, ESpoutSendTextureFrom SendTextureFrom, UTextureRenderTarget2D* TextureRenderTarget2D)",
    purpose: "Publishes a texture to Spout. The GPU copy runs on the render thread and does not stall the game thread. Send Texture From defaults to Game Viewport Only. <code>Camera</code> is refused with false and a throttled warning: it is a source of the Spout Sender actor and the Spout Camera Sender component, and a node call names no camera.",
    inputs: [
      ["SpoutName", "FName — unique, stable stream name. Must match the receiver exactly, including case."],
      ["SendTextureFrom", "ESpoutSendTextureFrom — <code>GameViewportOnly</code> (default, shown as Game Viewport Only), <code>GameViewport</code> (Game Viewport (Whole Window)) or <code>TextureRenderTarget2D</code>."],
      ["TextureRenderTarget2D", "UTextureRenderTarget2D* — required for the render-target source; ignored for the two viewport sources."]
    ],
    returns: "true when the send was accepted or queued; false on invalid input (a null render target, no game viewport, Spout unavailable). Game Viewport Only also returns false when the game viewport's rectangle cannot be resolved, for example outside Play in the editor.",
    when: "Every frame on Event Tick, or on a looping timer, continuously.",
    mistakes: ["An empty render target with the TextureRenderTarget2D source.", "Calling it once instead of continuously.", "A name that does not match the receiver.", "Expecting it to send the level editor's viewport: only a Spout Sender actor with Send In Editor does."]
  },
  {
    name: "Spout Sender With Options", cat: "sender", ret: "bool",
    sig: "bool SpoutSenderWithOptions(FName SpoutName, ESpoutSendTextureFrom SendTextureFrom, UTextureRenderTarget2D* TextureRenderTarget2D, const FSpoutSendOptions& Options)",
    purpose: "Since 2.0. Spout Sender with output options: alpha, published format, colour values, size, vertical flip and a frame-rate cap (<code>FSpoutSendOptions</code>, see <a href=\"#output\">Output Options</a>). Leave Options unconnected, or use Make Spout Send Options with its defaults, and it is exactly Spout Sender; any other value adds one GPU pass per published frame for this name. A Game Viewport (Whole Window) name whose options start or stop changing its frames is closed and published again, so a receiver sees it restart once.",
    inputs: [
      ["SpoutName", "As Spout Sender."],
      ["SendTextureFrom", "As Spout Sender."],
      ["TextureRenderTarget2D", "As Spout Sender."],
      ["Options", "FSpoutSendOptions — make it with Make Spout Send Options. A change takes effect on the next published frame."]
    ],
    returns: "As Spout Sender. A frame the frame-rate cap skips returns true with nothing queued, and receivers keep the last frame.",
    when: "Every frame on Event Tick, or on a looping timer, continuously."
  },
  {
    name: "Close Sender", cat: "sender", ret: "void",
    sig: "void CloseSender(FName SpoutName)",
    purpose: "Removes the sender with this name and releases its shared handle. Scoped to the sender entry only, so a receiver using the same name is unaffected.",
    inputs: [["SpoutName", "FName — the sender stream to close."]],
    returns: "Nothing (void).",
    when: "When you want to stop publishing a stream."
  },
  {
    name: "Set Spout Frame Data", cat: "sender", ret: "bool",
    sig: "bool SetSpoutFrameData(FName SpoutName, const FString& Text, int32 BufferSize = 4096)",
    purpose: "Since 2.0. Sets a text that the sender of this name publishes with its frames, for receivers to read beside the picture: a frame number, a timecode, camera values as JSON, anything that describes the frame. Any receiver of the stream can read it, in this game with Get Spout Frame Data or in another Spout application through the Spout SDK's memory buffer (<code>ReadMemoryBuffer</code>). The text is written only when it changed; if another application is reading the buffer at that moment, the write is tried again with the next frame rather than waiting. Closing the sender removes its text.",
    inputs: [
      ["SpoutName", "FName — the sender's name."],
      ["Text", "FString — the text; every later frame of the name carries it until it is set again. An empty text clears it."],
      ["BufferSize", "int32 = 4096 (advanced pin) — the most bytes the text may take as UTF-8, 64 bytes to 1 MB. Fixed when the first frame with data is published; close the sender to change it."]
    ],
    returns: "true when the text was accepted. false, with a log warning, when it takes more bytes than the buffer (the text is not cut and the previous one stays), or for an empty name.",
    when: "Before the Spout Sender call of the frame the text belongs to."
  },
  {
    name: "Get Spout Frame Data", cat: "receiver", ret: "bool",
    sig: "bool GetSpoutFrameData(FName SpoutName, FString& Text)",
    purpose: "Since 2.0. Reads the text that the sender of this name publishes with its frames, from this game (Set Spout Frame Data) or from another Spout application that writes the Spout SDK's memory buffer (<code>WriteMemoryBuffer</code>). It does not need a receiver: reading the text does not receive the picture.",
    inputs: [["SpoutName", "FName — the sender's name."]],
    outputs: [["Text", "FString — the text of the frame most recently published; empty when there is none."]],
    returns: "true with the text while the sender runs and publishes data; false with an empty text otherwise. A sender that starts publishing data is found within half a second.",
    when: "After the receive of the same frame, so the text matches the picture the receive returned."
  },
  {
    name: "Get Spout Camera Data", cat: "receiver", ret: "bool",
    sig: "bool GetSpoutCameraData(FName SpoutName, FSpoutCameraData& CameraData)",
    purpose: "Since 2.0. Reads the view a camera sender rendered its latest frame with, when that sender publishes it (Publish Camera Data on the Spout Sender actor with Send From Camera, or on the Spout Camera Sender). Use it to drive a matching camera, a projection or an overlay in the receiving game. It reads the same buffer as Get Spout Frame Data, with the same timing.",
    inputs: [["SpoutName", "FName — the sender's name."]],
    outputs: [["CameraData", "FSpoutCameraData — frame, time, timecode, location, rotation, field of view, projection and size (see the struct below)."]],
    returns: "true with the record while the sender runs and publishes one. false, with CameraData unchanged, when it does not, or when its frame data is another text.",
    when: "After the receive of the frame."
  },
  {
    name: "Parse Spout Camera Data", cat: "utility", ret: "bool",
    sig: "bool ParseSpoutCameraData(const FString& Text, FSpoutCameraData& CameraData)",
    purpose: "Since 2.0. Reads a camera record from a text, for example one Get Spout Frame Data returned or one saved earlier. Pure: it has no execution pins.",
    inputs: [["Text", "FString — the record's JSON text."]],
    outputs: [["CameraData", "FSpoutCameraData — the record's values."]],
    returns: "true when the text is a camera record; false, with CameraData unchanged, otherwise.",
    when: "To read a camera record you already have as text."
  },
  {
    name: "Spout Receiver With Material", cat: "receiver", ret: "bool",
    sig: "bool SpoutReceiverWithMaterial(FName SpoutName, UMaterialInstanceDynamic* ConsumerMaterial, FName TextureParameterName, UTexture2D*& OutTexture, UTextureRenderTarget2D* OptionalOutputRenderTarget = nullptr, ESpoutColorSpace ColorSpace = ESpoutColorSpace::Auto, bool bAsyncReceive = true, ESpoutReceiveAlpha Alpha = ESpoutReceiveAlpha::Use)",
    purpose: "Recommended for Blueprint. Create a material instance once with Unreal's Create Dynamic Material Instance node, keep it in a variable and pass it to Consumer Material on each receive: the receiver allocates no material. Null receives the texture only. True means the request was accepted; the copy happens later on the render thread. One texture is shared per sender name.",
    inputs: [
      ["SpoutName", "FName — must match the sender exactly, including case."],
      ["ConsumerMaterial", "UMaterialInstanceDynamic* — your material instance; the received texture is bound to its parameter. Null for texture-only use."],
      ["TextureParameterName", "FName — the texture parameter to bind. <code>SpoutTexture</code> when empty."],
      ["OptionalOutputRenderTarget", "UTextureRenderTarget2D* — advanced: also copy each frame into it. Its format must match the received texture and it must be single-sampled; a mismatched target is left untouched and the mismatch is logged."],
      ["ColorSpace", "ESpoutColorSpace — advanced: Auto, sRGB or Linear (see <a href=\"#receiver\">Receiver Workflow</a>)."],
      ["bAsyncReceive", "bool — advanced, shown as Async Receive, on by default."],
      ["Alpha", "ESpoutReceiveAlpha — advanced, since 2.0: Use, Ignore (opaque) or Invert."]
    ],
    outputs: [["Out Texture", "UTexture2D (by ref) — the received texture, owned by the plugin."]],
    returns: "true when the request was accepted. Color Space, Async Receive and Alpha belong to the name's receiver session: a call asking for other values than the open session's returns false without changing the existing output.",
    when: "On Event Tick or a timer."
  },
  {
    name: "Spout Receiver", cat: "receiver", ret: "bool",
    sig: "bool SpoutReceiver(const FName SpoutName, UMaterialInterface* InputMaterial, FName TextureParameterName, UMaterialInstanceDynamic*& OutMat, UTexture2D*& OutTexture, UTextureRenderTarget2D* OptionalOutputRenderTarget = nullptr, ESpoutColorSpace ColorSpace = ESpoutColorSpace::Auto, bool bAsyncReceive = true, ESpoutReceiveAlpha Alpha = ESpoutReceiveAlpha::Use)",
    purpose: "Receives a stream and updates the outputs. Optional Output Render Target, Color Space, Async Receive and Alpha are advanced pins. Out Mat and Out Texture are outputs, not ownership: the received texture belongs to the plugin while the receiver is open. They are only assigned on success, so a sender dropout does not orphan anything.",
    inputs: [
      ["SpoutName", "FName — must match the sender exactly, including case."],
      ["InputMaterial", "UMaterialInterface* — optional base material to create a dynamic instance from; leave empty for the texture only."],
      ["TextureParameterName", "FName — texture parameter to bind. <code>SpoutTexture</code> when empty."],
      ["OptionalOutputRenderTarget", "UTextureRenderTarget2D* — advanced: the frame is also copied into it. It must have the received texture's pixel format (the incoming one, or RGBA16f for a 10-bit sender received with sRGB) and be single-sampled; it is resized automatically."],
      ["ColorSpace", "ESpoutColorSpace — advanced. Auto (default) decodes 8-bit frames as sRGB and reads 10-bit and float frames as linear; Linear decodes nothing; sRGB decodes sRGB-encoded values, including 10-bit ones, and is refused for float frames. Receive an Unreal viewport stream with sRGB."],
      ["bAsyncReceive", "bool — advanced, shown as Async Receive, on by default."],
      ["Alpha", "ESpoutReceiveAlpha — advanced, since 2.0: Use (default), Ignore (each frame opaque) or Invert (1 - alpha)."]
    ],
    outputs: [
      ["Out Mat", "UMaterialInstanceDynamic (by ref) — created from Input Material on the first call, with Out Texture bound to the parameter. Each graph gets its own."],
      ["Out Texture", "UTexture2D (by ref) — the received texture, shared by every consumer of the name, resized to the stream."]
    ],
    returns: "true when the named sender was found and a receive was enqueued. Branch on it.",
    when: "Every frame on Event Tick, or on a timer.",
    mistakes: ["Not validating Out Mat / Out Texture before use: the sender may not be running yet.", "A texture parameter name that does not exist in the material.", "A name mismatch with the sender."]
  },
  {
    name: "Release Receiver Material Binding", cat: "receiver", ret: "bool",
    sig: "bool ReleaseReceiverMaterialBinding(FName SpoutName, UMaterialInstanceDynamic* ConsumerMaterial, FName TextureParameterName)",
    purpose: "Removes one material binding and keeps the receiver open. It restores the previous texture (or the engine default) only while the parameter still shows that receiver's image; later manual edits and bindings to other sender names are kept. Keep your material instance alive yourself.",
    inputs: [
      ["SpoutName", "FName — the received name."],
      ["ConsumerMaterial", "UMaterialInstanceDynamic* — the material instance you passed to Spout Receiver With Material."],
      ["TextureParameterName", "FName — the bound parameter. <code>SpoutTexture</code> when empty."]
    ],
    returns: "true when that binding existed and was released.",
    when: "When one material should stop showing the stream while others keep receiving it."
  },
  {
    name: "Set Spout Receiver Wait For Sender Sync", cat: "receiver", ret: "void",
    sig: "void SetSpoutReceiverWaitForSenderSync(FName SpoutName, bool bWait)",
    purpose: "Since 2.0. Makes the asynchronous receive of this name take each frame as soon as the sender signals that it published it, instead of looking for a new frame every quarter of a millisecond. The sender must signal frame sync: Signal Frame Sync in this plugin's output options, or <code>SetFrameSync</code> in an application built with the Spout SDK. Without signals the receiver still looks for a new frame every 2 ms. With several receivers of one sender, each signal wakes one of them; the others take the frame at their next 2 ms check. The synchronous receive does not wait.",
    inputs: [["SpoutName", "FName — the receiver's name."], ["bWait", "bool — true to wait for the sender's signal."]],
    returns: "Nothing (void).",
    when: "Once, before or after the first receive; it lasts until the receiver of the name is closed."
  },
  {
    name: "Close Receiver", cat: "receiver", ret: "void",
    sig: "void CloseReceiver(FName SpoutName, UTexture2D*& ReceivedTexture, UMaterialInstanceDynamic*& ReceivedMaterial)",
    purpose: "Closes the receiver session of a name for every graph and actor using it: cancels receives still queued, restores parameters it still owns and releases the received texture to the engine. The name decides what is released: pass back the Out Texture and Out Mat you got and both are cleared; anything else is left as it was, with a warning.",
    inputs: [
      ["SpoutName", "FName — the receiver to close."],
      ["ReceivedTexture, ReceivedMaterial", "By reference; cleared on success."]
    ],
    returns: "Nothing (void).",
    when: "When a receiver is no longer needed, to avoid per-name resource growth.",
    mistakes: ["Keeping the old texture in a UMG image or another material after a close: it stops updating. Read Out Texture again."]
  },
  {
    name: "List Spout Senders", cat: "info", ret: "bool",
    sig: "bool ListSpoutSenders(TArray<FSpoutSenderInfo>& Senders)",
    purpose: "Lists the Spout senders running on this machine: name, size, format and bits per channel, the application that publishes it, whether this game publishes it, and whether its texture is on Unreal's graphics card (a sender on another GPU cannot be received).",
    inputs: [["Senders", "TArray<FSpoutSenderInfo>& — emptied first, then filled."]],
    returns: "false when the list could not be read.",
    when: "To pick a sender, or to see why one cannot be received."
  },
  {
    name: "Get Spout Receiver Session Info", cat: "info", ret: "FSpoutReceiverSessionInfo",
    sig: "FSpoutReceiverSessionInfo GetSpoutReceiverSessionInfo(FName SpoutName)",
    purpose: "A pure node. Describes the receiver session of a name (open or not, its receive mode, Color Space and Alpha, the actors and Blueprint or C++ callers using it) and the outcome of the last receive call, in words that name the setting to change: for example Stream Queue Full, Sender On Another GPU or Alpha Conflict.",
    inputs: [["SpoutName", "FName — the received name."]],
    returns: "FSpoutReceiverSessionInfo.",
    when: "When a receiver stays black."
  },
  {
    name: "Get Spout Stream Status", cat: "info", ret: "FSpoutStreamStatus",
    sig: "FSpoutStreamStatus GetSpoutStreamStatus(FName SpoutName, ESpoutType Type)",
    purpose: "The state of one role of a name: active, pending commands, accepted and rejected requests, submitted frames, access misses (transfers skipped because a peer still held the shared texture after the access wait), native failures and the last native error. For a receiver also the requested and effective receive mode, and why they differ.",
    inputs: [["SpoutName", "FName — the stream."], ["Type", "ESpoutType — Sender or Receiver."]],
    returns: "FSpoutStreamStatus. bHasFrame means a frame was submitted, not that another application displayed it.",
    when: "For diagnostics and on-screen status."
  },
  {
    name: "Get Spout Runtime Status", cat: "info", ret: "FSpoutRuntimeStatus",
    sig: "FSpoutRuntimeStatus GetSpoutRuntimeStatus()",
    purpose: "Plugin-wide state: interop availability, active roles, pending and peak commands, rejected admissions, and current, peak and rejected resource reservations. Querying does not initialize the interop device.",
    returns: "FSpoutRuntimeStatus.",
    when: "For diagnostics."
  },
  {
    name: "Spout Info (deprecated)", cat: "info", ret: "bool",
    sig: "bool SpoutInfo(TArray<FSenderStruct>& Senders)",
    purpose: "Deprecated in 2.0: use List Spout Senders, which also reports each sender's format, whether it is published by this game and whether it can be received. The node still works and shows a deprecation warning when a Blueprint that uses it is compiled. Fills an array with one entry per active sender. Only Name, Width, Height and bIsAlive are populated; List Spout Senders gives more.",
    inputs: [["Senders", "TArray<FSenderStruct>& — one entry per active sender."]],
    returns: "true if the registry was queried, false if Spout is unavailable.",
    when: "For discovery and debugging, for example a dropdown of available senders."
  },
  {
    name: "Get Sender Info (deprecated)", cat: "info", ret: "bool",
    sig: "bool GetSenderInfo(FName SpoutName, FSenderStruct& OutSenderStruct)",
    purpose: "Deprecated in 2.0: use List Spout Senders and look for the name in its result. The node still works and shows a deprecation warning when a Blueprint that uses it is compiled. Looks up one sender by name. Fills Name, Width, Height and bIsAlive.",
    inputs: [["SpoutName", "FName — the sender to look up."], ["OutSenderStruct", "FSenderStruct& — filled with Name, Width, Height, bIsAlive."]],
    returns: "true if a sender with that name exists.",
    when: "To query one known sender's size and alive state."
  },
  {
    name: "Set Max Senders", cat: "utility", ret: "int32",
    sig: "int32 SetMaxSenders(int32 Max)",
    purpose: "Sets the maximum number of senders Spout's shared registry tracks and returns the limit actually in effect afterwards. It does not echo the requested value back.",
    inputs: [["Max", "int32 — the new maximum (accepted range 1–1024)."]],
    returns: "The limit in effect afterwards. 0 when nothing was changed: the value was outside 1–1024 or Spout is unavailable.",
    when: "When you need more (or fewer) concurrent senders than Spout's registry allows."
  },
  {
    name: "Get Max Senders (deprecated)", cat: "utility", ret: "void",
    sig: "void GetMaxSenders(int32& Max)",
    purpose: "Deprecated in 2.0: use Get Max Spout Senders, the pure node that returns the same value. The node still works and shows a deprecation warning when a Blueprint that uses it is compiled. Reads the current maximum sender count into Max.",
    inputs: [["Max", "int32& — receives the current maximum sender count."]],
    returns: "Nothing (void); the value comes back through Max.",
    when: "To read the registry's sender capacity."
  },
  {
    name: "Get Max Spout Senders", cat: "utility", ret: "int32",
    sig: "int32 GetMaxSpoutSenders()",
    purpose: "The same limit as the deprecated Get Max Senders, as a pure node that returns it: no execution pins needed.",
    returns: "The maximum sender count; 0 when Spout is unavailable.",
    when: "To read the limit inside an expression."
  },
  {
    name: "Create Texture Render Target 2D", cat: "utility", ret: "UTextureRenderTarget2D*",
    sig: "UTextureRenderTarget2D* CreateTextureRenderTarget2D(int32 Width = 1024, int32 Height = 768, EPixelFormat Format = PF_B8G8R8A8, bool bForceLinearGamma = true)",
    purpose: "Creates a render target at runtime, sets wrap addressing on both axes and initializes its resource. The result is NOT rooted: keep a reference to it, exactly as with Unreal's Create Render Target 2D.",
    inputs: [
      ["Width", "int32 = 1024 — render target width."],
      ["Height", "int32 = 768 — render target height."],
      ["Format", "EPixelFormat = PF_B8G8R8A8 — supported: B8G8R8A8, R8G8B8A8, A2B10G10R10, FloatRGBA."],
      ["bForceLinearGamma", "bool = true — decides what an 8-bit target's bytes contain; the sender publishes plain _UNORM either way. true stores linear values (set the receiver's Color Space to Linear); false stores sRGB-encoded bytes, the Spout convention, which a receiver on Auto reads correctly."]
    ],
    returns: "The new UTextureRenderTarget2D, or null for invalid dimensions or a pixel format the plugin cannot share. Not rooted.",
    when: "To make a render target in Blueprint at runtime instead of authoring an asset."
  }
];

/* ---- Enums (Docs/BLUEPRINT_API.md) ---- */
SPOUT.enums = [
  { name: "ESpoutSendTextureFrom", values: ["GameViewport", "TextureRenderTarget2D", "GameViewportOnly", "Camera"], note: "Shown as Game Viewport (Whole Window), Texture Render Target 2D, Game Viewport Only (the node's default) and Camera (2.0; actor and component only)." },
  { name: "ESpoutColorSpace", values: ["Auto", "SRGB", "Linear"], note: "How a receiver reads the bytes. One per receiver session." },
  { name: "ESpoutReceiveAlpha", values: ["Use", "Ignore", "Invert"], note: "Since 2.0. What a receiver does with alpha. One per receiver session." },
  { name: "ESpoutReceiveMode", values: ["Synchronous", "Async"], note: "Async is shown as Async Receive, the default. Saved values of its 1.x name, AsyncBeta, load as Async." },
  { name: "ESpoutSendAlpha", values: ["Unchanged", "Opaque", "Invert", "Premultiply", "Auto"], note: "Since 2.0. Output option." },
  { name: "ESpoutSendFormat", values: ["SameAsSource", "Bgra8", "Rgba16Float"], note: "Since 2.0. Output option Publish As." },
  { name: "ESpoutSendColor", values: ["Auto", "SRGB", "Linear"], note: "Since 2.0. Output option Color." },
  { name: "ESpoutSendSize", values: ["SameAsSource", "Percentage", "Fixed"], note: "Since 2.0. Output option Output Size." },
  { name: "ESpoutType", values: ["Sender", "Receiver"], note: "The role of a name." }
];

/* ---- FSenderStruct fields: [name, type, populated by the Info nodes] ---- */
SPOUT.structFields = [
  ["Name", "FName", true],
  ["bIsAlive", "bool", true],
  ["SpoutType", "ESpoutType", false],
  ["Width", "int32", true],
  ["Height", "int32", true],
  ["TextureColor", "UTexture2D*", false],
  ["MaterialInstanceColor", "UMaterialInstanceDynamic*", false],
  ["UserBaseMaterial", "UMaterialInterface*", false],
  ["UserTextureParameter", "FName (default SpoutTexture)", false],
  ["OutputRenderTarget", "UTextureRenderTarget2D* (unused)", false]
];

/* ---- FSpoutSendOptions fields: [field, type, default, meaning] (since 2.0) ---- */
SPOUT.sendOptionsFields = [
  ["Alpha", "ESpoutSendAlpha", "Unchanged", "Opaque (alpha 1); Invert (1 - alpha, for a Scene Capture's inverse opacity); Premultiply (colour multiplied by alpha); Auto (opaque for viewport and camera sources, unchanged for render targets)."],
  ["PublishAs", "ESpoutSendFormat", "SameAsSource", "Bgra8 (8-bit BGRA, accepted by every receiver); Rgba16Float (16-bit float RGBA)."],
  ["Color", "ESpoutSendColor", "Auto", "Auto (8-bit carries sRGB display values, 16-bit float linear values, Same As Source unchanged); SRGB (display values, what the viewport shows); Linear (display sources are decoded)."],
  ["Size", "ESpoutSendSize", "SameAsSource", "Percentage (SizePercentage, 1 to 400, default 50); Fixed (FixedSize, default 1920x1080). A reduction is filtered."],
  ["bFlipVertically", "bool", "false", "Publishes the picture upside down."],
  ["bSignalFrameSync", "bool", "false", "Since 2.0 (advanced, shown as Signal Frame Sync). Signals the Spout SDK's frame sync event after each published frame, so receivers that wait for it take the frame at once. Adds no GPU pass."],
  ["MaxFrameRate", "float", "0", "The most frames published per second; 0 publishes every frame. Frames may come up to 40% of an interval early, so jittering frame times do not lose frames to the cap."]
];

/* ---- FSpoutCameraData fields: [field, type, meaning] (since 2.0) ---- */
SPOUT.cameraDataFields = [
  ["Frame", "int64", "The sending game's frame number. Increases by one per engine frame; use it to tell frames apart."],
  ["Time", "double", "The sending world's time, in seconds."],
  ["Timecode", "FString", "The engine's timecode for the frame (hh:mm:ss:ff), empty when the sending game has none."],
  ["TimecodeRate", "FFrameRate", "The timecode's frame rate; 0/1 without a timecode."],
  ["Location", "FVector", "The camera's world location, in centimetres."],
  ["Rotation", "FRotator", "The camera's world rotation."],
  ["FieldOfView", "float", "The horizontal field of view, in degrees (a Cine Camera's, from its filmback and focal length)."],
  ["bOrthographic", "bool", "True for an orthographic camera."],
  ["OrthoWidth", "float", "The orthographic view width, in centimetres."],
  ["Width, Height", "int32", "The size of the frame the camera was rendered at."]
];

/* ---- Output options as the Details panel shows them: [option, values, what it does] (Docs/SENDER.md) ---- */
SPOUT.outputOptions = [
  ["Alpha", "Unchanged, Opaque, Invert, Premultiply, Auto", "Opaque sends alpha 1: a standard Unreal scene writes alpha 0 into the viewport, which many receivers show as transparent or empty. Invert sends 1 - alpha: a Scene Capture 2D writes inverse opacity. Premultiply multiplies colour by alpha. Auto is opaque for viewport and camera sources and unchanged for render targets."],
  ["Publish As", "Same As Source, 8-bit (most compatible), 16-bit Float", "8-bit publishes BGRA8, the format every receiver accepts (some, such as the OBS Spout2 plugin, are reported to accept 8-bit only). 16-bit Float publishes RGBA16F."],
  ["Color", "Auto, sRGB (match the viewport), Linear", "The values published. Auto follows the format: 8-bit carries sRGB display values, 16-bit float linear values, Same As Source sends them unchanged. sRGB sends what the Unreal viewport shows, Linear sends linear values."],
  ["Output Size", "Same As Source, Percentage, Fixed Size", "Scales the published frame. A reduction is filtered (several samples per pixel), so it does not shimmer. A fixed size stretches the picture when the aspect ratios differ."],
  ["Flip Vertically", "on or off", "Publishes the picture upside down, for receivers that expect the first row at the bottom."],
  ["Max Frame Rate", "frames per second, 0 for every frame", "Publishes at most that many frames per second. Frames in between are skipped (a skipped frame still returns true): receivers keep the last one, and the copy, or for a camera the scene render, is saved."]
];

/* ---- Placeable actors and the camera component: Details settings [setting, default, same as / notes] ---- */
SPOUT.actors = [
  {
    id: "actor-sender", name: "Spout Sender", cls: "ASpoutSenderActor", icon: "send",
    intro: "Sends every frame while playing (Tick, after the frame's game work), and in the editor with Send In Editor. Stops on Enabled off, on removal and at the end of Play, closing only its own name.",
    rows: [
      ["Enabled", "on", "Off stops and closes the stream at once."],
      ["Spout Name", "unique per placement (UE Spout Sender, UE Spout Sender 2, ...)", "Spout Sender: Spout Name."],
      ["Send From", "Game Viewport Only", "Spout Sender: Send Texture From, plus Camera."],
      ["Texture Render Target", "none (shown for the render-target mode)", "Spout Sender: Texture Render Target 2D."],
      ["Send In Editor", "off", "Also send while the level is edited (Startup Policy Editor and Play): Game Viewport Only sends the level editor's active viewport, Game Viewport (Whole Window) its window."],
      ["Paused (2.0)", "off", "Keeps the name published but sends no new frames; receivers keep the last one."],
      ["Output: Alpha, Publish As, Color, Output Size, Flip Vertically, Max Frame Rate (2.0)", "the FSpoutSendOptions defaults; Alpha Auto for a sender placed or spawned since 2.0", "Spout Sender With Options: Options."],
      ["Camera, Camera Resolution (1920x1080), Match Camera Aspect Ratio (on), Camera Show Only Actors, Camera Hidden Actors (2.0)", "shown for Send From Camera", "The camera sent and how it is rendered."],
      ["Publish Camera Data (2.0)", "off; shown for Send From Camera", "Each frame carries the view it was rendered with, read by Get Spout Camera Data."],
      ["Status, Publishing", "read-only", "Get Spout Stream Status. Publishing is true only while the published frame count advances."]
    ],
    notes: [
      "One name, one source: it does not start on a name another sender actor, a Blueprint or C++ sender of this game, or another application already publishes, and Status says which.",
      "Render-target mode without a target, or Send From Camera without a camera: nothing is sent; Status, one log warning and a Map Check error say so.",
      "Blueprint: Set Enabled, Set Spout Name, Set Source, Set Paused (immediately), Set Send Options and Set Camera (from the next frame). Use Enabled rather than toggling tick."
    ]
  },
  {
    id: "actor-camera", name: "Spout Camera Sender", cls: "USpoutCameraSenderComponent", icon: "target",
    intro: "Since 2.0. A component (Add > Spout Camera Sender) for a camera actor, or any actor or Blueprint with a camera component: it sends that camera's view by itself. It is a Scene Capture 2D that follows the camera every frame and renders into its own 16-bit float render target, Final Color (with tone curve).",
    rows: [
      ["Enabled", "on", "Off stops and closes the stream at once."],
      ["Spout Name", "UE Spout Camera, made unique in the level", ""],
      ["Camera", "empty: the camera of the component's actor", "Another actor with a camera component."],
      ["Resolution", "1920x1080", "The width and height rendered."],
      ["Match Camera Aspect Ratio", "on", "The height is the width divided by the camera's aspect ratio."],
      ["Paused, Send In Editor", "off", "As on the Spout Sender actor."],
      ["Publish Camera Data", "off", "Each frame carries the view it was rendered with, read by Get Spout Camera Data."],
      ["Output options", "Alpha Auto, the rest at their defaults", "Publish As Same As Source publishes 8-bit display values (what the viewport shows); 16-bit Float publishes the linear values."],
      ["Status, Publishing", "read-only", "As on the Spout Sender actor."]
    ],
    notes: [
      "It claims its name, hands it to Play, pauses with the level viewport and reports Status exactly as the Spout Sender actor does.",
      "The scene is rendered once more for it, at its Resolution, only for the frames it publishes: Max Frame Rate renders less often.",
      "Its Scene Capture settings (Show Only and Hidden actors, show flags) apply. Blueprint: Set Enabled, Set Spout Name, Set Paused; Get Camera Render Target returns the render target it renders into."
    ]
  },
  {
    id: "actor-receiver", name: "Spout Receiver", cls: "ASpoutReceiverActor", icon: "receive",
    intro: "Receives a stream and shows it on its own unlit screen, sized to the stream, while playing, and in the editor with Receive In Editor.",
    rows: [
      ["Enabled", "on", "Off releases this actor's use of the stream at once."],
      ["Sender Name", "empty: a sender of another application", "Spout Receiver: Spout Name."],
      ["Choose Running Sender (editor)", "-", "List Spout Senders: fills Sender Name; shows each sender's size and format and marks senders on another GPU."],
      ["Receive In Editor", "off", "Also receive, and show the screen, while the level is edited."],
      ["Color Space", "Auto", "Color Space."],
      ["Alpha (2.0)", "Use", "Alpha."],
      ["Async Receive (advanced)", "on", "Async Receive."],
      ["Output Render Target", "none", "Optional Output Render Target."],
      ["Show Display, Display Height (180 cm), Keep Aspect Ratio, When Sender Is Lost (Hold Last Frame), Brightness", "-", "The actor's screen."],
      ["Display Material (advanced)", "M_SpoutDisplayUnlit", "Input Material / Consumer Material."],
      ["Texture Parameter Name (advanced)", "SpoutTexture", "Texture Parameter Name."],
      ["State, Status, Connected Sender Name, Received Size, Applied Settings", "read-only", "Get Spout Stream Status."]
    ],
    notes: [
      "Sender Name empty: Spout's active sender if another application publishes it, otherwise the first sender of another application; this game's own senders are never chosen automatically.",
      "State: Waiting (no sender yet, or it stopped), Request Accepted (no frame yet, or none for a second), Receiving (frames arrive), Refused (a configuration problem; Status says what to change, retried every 2 s).",
      "Color Space, Alpha and Async Receive belong to the stream, shared by all its consumers: an actor joining a stream opened with other settings uses those and says so in Status; as the stream's only user, changing them reopens it (a frame or two of No-Signal).",
      "Output Render Target is used only when its format matches the stream (RGBA8 for 8-bit, RGB10A2 for 10-bit with Auto, RGBA16f for 10-bit with sRGB and for float streams) and Auto Generate Mips is off; otherwise Status names the format it needs.",
      "Disabling or removing a receiver releases only its own material binding and output target; the stream closes when no other actor uses it and no Blueprint or C++ caller received it. Blueprint: Set Enabled, Set Sender Name, Set Output Render Target."
    ]
  }
];

/* ---- Project Settings > Plugins > Spout (since 1.1) ---- */
SPOUT.projectSettings = [
  ["Startup Policy", "Play only", "Play only: streams run while the game plays. Editor and Play: actors with Send In Editor or Receive In Editor also run while the level is edited."],
  ["Default Sender Name", "UE Spout Sender", "The name a Spout Sender actor gets when it is placed; a number is added when the name is taken."],
  ["Access Wait (ms)", "2", "r.Spout.AccessWaitMs: the longest one shared-texture access attempt waits for a peer (0 to 10)."],
  ["Max Active Streams, Max Pending Commands, Max Pending Per Stream, Max Consumers Per Receiver, Max Texture Dimension, Max Frame (MiB), Max Retained (MiB)", "32, 128, 4, 32, 8192, 128, 1024", "The r.Spout.* limits of the same names. A request over a limit is refused."]
];

/* ---- Troubleshooting matrix (Docs/TROUBLESHOOTING.md) ---- */
SPOUT.troubleshooting = [
  { symptom: "Plugin does not compile", fix: "Confirm the plugin is in the project's Plugins/ folder and you are on UE 5.3 to 5.9 with Visual Studio 2022, its C++ toolchain and a matching Windows SDK. Regenerate project files and rebuild; after an engine upgrade, clean first." },
  { symptom: "Build aborts instantly: \"Could not find definition for module 'SpoutPlugin'\"", fix: "The plugin folder has no Source/, so UnrealBuildTool cannot find SpoutPlugin.Build.cs. Use a copy that includes Source/ (every current release ZIP does), then delete the plugin's Binaries and Intermediate folders, regenerate and rebuild." },
  { symptom: "Module 'SpoutPlugin' could not be loaded", fix: "The binary must match your exact engine version, and Spout.dll must be at Plugins/SpoutPlugin/Binaries/Win64/ beside UnrealEditor-SpoutPlugin.dll. Read the log: on success the plugin logs \"Loaded Spout.dll from '&lt;path&gt;'.\"; otherwise it names the paths it checked." },
  { symptom: "Spout.dll missing", fix: "Precompiled releases ship it in Binaries/Win64. Otherwise rebuild from source (it is staged automatically) or copy it from Source/ThirdParty/Spout/lib/amd64/." },
  { symptom: "Works in the editor but not in a packaged build", fix: "Confirm Spout.dll is next to the game executable, and that the packaged game runs on DX12 (the classic cause: the editor and the game end up on different RHIs). Package in Development to read the log, since Shipping compiles logging out." },
  { symptom: "Packaging the project fails", fix: "Package with Visual Studio 2022 (C++ workload, MSVC toolchain, a supported Windows SDK). In a Blueprint-only project, add a C++ class (Tools > New C++ Class) and package again, so Unreal compiles the plugin into the game." },
  { symptom: "Sender does not appear in the external application", fix: "Confirm DirectX 12 (the log says \"SpoutPlugin requires DX12 RHI; interop disabled for this session.\" otherwise), that the sender is called continuously, that only one sender uses the name, and for the viewport sources that the window is rendering and not minimized. \"Spout interop initialized:\" in the log confirms the interop came up." },
  { symptom: "The picture is transparent, empty or black in the receiving application", fix: "A standard Unreal scene writes alpha 0 into the viewport. Set the sender's Alpha to Opaque (Spout Sender With Options or the actor's Output section; a Spout Sender placed since 2.0 starts with Alpha Auto, opaque for viewport and camera sources), or set the receiving Unreal's Alpha to Ignore. A Scene Capture 2D writes inverse opacity: use Alpha Invert." },
  { symptom: "The receiving application shows nothing for a 10-bit or float stream", fix: "Some applications accept 8-bit streams only (the OBS Spout2 plugin is reported to). Unreal's viewport is 10-bit by default: send it with Publish As 8-bit, or use the Spout Camera Sender, which publishes 8-bit by default." },
  { symptom: "Wrong colours or gamma", fix: "Without output options the sender changes no pixels: start with Final Color (HDR) in Linear Working Color Space and an RGBA8 sRGB render target. A 16-bit float or 10-bit render target that looks too dark elsewhere holds linear values: send it with Publish As 8-bit or Color sRGB. A Force Linear Gamma source needs Color Space Linear on the receiver." },
  { symptom: "Viewport stream too bright in Unreal", fix: "The viewport is sent as display (sRGB-encoded) values in 10 bits, which Auto reads as linear. Set Color Space to sRGB on the receiving Unreal; an Optional Output Render Target must then be RGBA16f." },
  { symptom: "Receiver returns an invalid texture or material", fix: "Exact name match; check the return value and validate Out Mat / Out Texture; the Texture Parameter Name must exist in the material. Get Spout Receiver Session Info gives the last outcome: Stream Queue Full means a fifth consumer of one stream (raise Max Pending Per Stream), Sender On Another GPU means the sender runs on another graphics card." },
  { symptom: "Editor streams do not run (Send In Editor, Receive In Editor)", fix: "Startup Policy must be Editor and Play. A level viewport must be Realtime (Ctrl+R). They also pause whenever Unreal is in the background with Editor Preferences > General > Performance > Use Less CPU when in Background on: the Status names that setting, and turning it off keeps them running." },
  { symptom: "Log: \"shared-texture access was unavailable\"", fix: "Not an error: another application still held the shared texture after the access wait (r.Spout.AccessWaitMs, default 2 ms). The sender skips that frame and publishes the next; the receiver copies the newest frame on a later call. Throttled to one line per stream every 5 seconds; Get Spout Stream Status counts every miss in AccessMisses. Several locked streams add up." },
  { symptom: "Frames skip or repeat, with no access misses", fix: "Sampling, not contention: the receiver reads once per Unreal frame and a sender at the same frame rate drifts in and out of alignment with it. r.Spout.AccessWaitMs does not change this; a higher Unreal frame rate reduces it but does not guarantee every frame." },
  { symptom: "Black texture from SceneCapture2D", fix: "Set Capture Source to Final Color (HDR) in Linear Working Color Space and work through the black-output checklist (section 13)." },
  { symptom: "Stream name mismatch", fix: "Names are case-sensitive and must match exactly. List Spout Senders (or Spout Info) shows the exact names registered." },
  { symptom: "Multiple senders conflict", fix: "Only one sender may own a name at a time. Give each stream a unique, stable name." },
  { symptom: "Performance drops", fix: "Leave r.Spout.GPUReceiver at its default of 1; reduce resolution or update rate; use Max Frame Rate on a sender; prefer a timer over Tick when full frame rate is not needed." },
  { symptom: "Crashes or instability", fix: "Update GPU drivers; avoid swapping render target resources while a sender or receiver is active; test resolutions and formats; reproduce in a minimal project before reporting." },
  { symptom: "External app cannot see the stream", fix: "Confirm the application supports the Spout version and format in use, and that both applications run on the same GPU." },
  { symptom: "After an engine upgrade", fix: "Clean rebuild: delete Project/Binaries, Project/Intermediate, Plugins/SpoutPlugin/Binaries and Plugins/SpoutPlugin/Intermediate, regenerate project files and rebuild. Binaries built for another engine version do not load." }
];

SPOUT.firstChecks = [
  "DX12 enabled?", "Spout.dll present?", "Exact name match?",
  "Sender called continuously?", "Same GPU?", "Alpha opaque for the receiving app?",
  "Correct SceneCapture2D Capture Source?", "Editor streams: Startup Policy and Realtime?"
];

/* ---- Limitations (Docs/LIMITATIONS.md, condensed) ---- */
SPOUT.limitations = [
  "Windows 64-bit with Unreal's DirectX 12 RHI only; other RHIs disable the plugin with one warning.",
  "Both applications must use the same GPU. A sender on another graphics card is refused with one warning naming both GPUs, and List Spout Senders marks it. No cross-machine or network sharing.",
  "Device removal (a driver reset) requires an application restart.",
  "Supported engines: UE 5.3 to 5.9. A binary matches exactly one engine version.",
  "Shared formats: BGRA8, RGBA8, RGB10A2 and RGBA16F; anything else is refused with a warning, never reinterpreted.",
  "No tone mapping, exposure or gamut conversion. Without output options the sender changes no pixels; every 8-bit source is published as plain _UNORM, never _UNORM_SRGB, which Spout's OpenGL receivers refuse.",
  "Spout carries no colour information: an sRGB and a Force Linear Gamma render target both publish _UNORM, and a 10-bit frame of display values (a viewport) looks like one of linear values. The receiver's Color Space must be set to match; HDR back buffers (PQ, scRGB) are not decoded.",
  "Output options cost one GPU pass per published frame and one more texture of the output's size. Measured on one RTX 5080 laptop: about as long as a plain copy (12 µs at 1080p, 40 to 41 µs at 4K into 8-bit, against 11 and 36 µs).",
  "A camera sender renders the scene again at its own resolution. A Scene Capture is not always identical to the main viewport: some screen-space effects, the HUD and UMG widgets are not in it.",
  "One sender per name in a process. Consumers of one received name share one receiver session: one Color Space, one receive mode and one Alpha, until Close Receiver.",
  "Receiving samples a stream once per Unreal frame and does not queue frames: at equal frame rates single frames are skipped and repeated near alignment (87 to 89 % delivery in individual 10-second windows at 60 fps, about 99 % over whole runs).",
  "The access wait (r.Spout.AccessWaitMs, default 2 ms) applies per attempt, not per frame, so several locked streams add up: a peer locking eight 1080p streams added about 13 ms of render-thread waiting per frame in testing.",
  "Editor streams need Startup Policy Editor and Play and a Realtime level viewport, and pause while Unreal is in the background with Use Less CPU when in Background on.",
  "Operational limits (r.Spout.*) refuse requests beyond them: 32 active streams, 4 pending commands per stream (a fifth consumer of one stream), 8192 pixels per side, 128 MiB per frame, 1024 MiB retained.",
  "Spout Info and Get Sender Info populate only Name, Width, Height and bIsAlive; List Spout Senders gives format, application and GPU.",
  "A successful call means accepted work, not proof that another application displayed a frame. Qualify your pipeline with known pixels and the receiving application."
];

/* ---- Best practices ---- */
SPOUT.bestPractices = [
  "Start with the drag-and-drop Spout Sender and Spout Receiver actors; move to Blueprint nodes when you need control the actors do not give.",
  "Use stable, unique Spout names and keep sender and receiver names identical, including case.",
  "Send Game Viewport Only rather than the whole window: no editor panels in Play In Editor, and a cheaper stream.",
  "Keep viewport streams opaque (Alpha Auto or Opaque) unless the receiver needs Unreal's alpha.",
  "Publish 8-bit when the receiving application is unknown: it is the format every receiver accepts.",
  "Cap the frame rate (Max Frame Rate) when the receiver does not need every frame, above all for camera senders.",
  "Receive another Unreal's viewport stream with Color Space sRGB.",
  "Validate Out Mat and Out Texture before using them, and close receivers you no longer need.",
  "For SceneCapture2D sends, start with Final Color (HDR) in Linear Working Color Space and an RGBA8 sRGB render target.",
  "Record the engine version and the plugin version together; binaries are version-specific."
];

/* ---- Performance ---- */
SPOUT.performance = [
  "Cost scales with texture resolution on both send and receive. Start lower and raise as needed.",
  "The send path is a GPU copy: no CPU readback, no disk or network transfer.",
  "Output options add one GPU pass per published frame, about as long as a plain copy of the frame; with every option at its default nothing extra runs.",
  "A camera sender renders the scene again at its own resolution; Max Frame Rate skips the render of the frames it does not publish.",
  "Leave r.Spout.GPUReceiver at its default of 1. The legacy path (0) adds a full-frame copy, map and upload each frame.",
  "Async Receive (the default) moves the receive wait off the render thread: a worker takes the sender's texture and the render thread only queues a copy of the newest completed image.",
  "Use a timer instead of Tick, or Max Frame Rate on a sender, when you do not need full frame-rate output.",
  "Watch large textures: a 4K stream at full frame rate costs far more than 1080p."
];

/* ---- Example content (Docs/USER_MANUAL_SOURCE.md, Appendix) ---- */
SPOUT.examples = [
  ["Examples/BP_SpoutSenderExample", "Example Blueprint sender: sends RT_SpoutSenderExample as UESpout_Test_Example."],
  ["Examples/BP_SpoutReceiverExample", "Example Blueprint receiver: receives UESpout_Test_Example by default (editable Spout Name), shows it unlit, and copies it into an Output Render Target only when one is set."],
  ["Materials/M_SpoutMaterial", "Lit material with a SpoutTexture texture parameter for received streams."],
  ["Materials/M_SpoutDisplayUnlit", "The unlit screen material of the Spout Receiver actor and the receiver example."],
  ["Materials/T_SpoutDisplayDefault", "The screen material's default texture."],
  ["Examples/RT_SpoutSenderExample", "Example render target for sending."],
  ["Examples/RT_SpoutReceiverExample", "An 8-bit render target you can set as the receiver example's Output Render Target."]
];

/* ---- Glossary ---- */
SPOUT.glossary = [
  ["Spout", "Windows GPU texture-sharing technology between real-time applications."],
  ["Sender", "An application, actor or Blueprint call publishing a shared texture under a name."],
  ["Receiver", "An application, actor or Blueprint call reading a shared texture by name."],
  ["Render target", "A UTextureRenderTarget2D: a texture Unreal can render into."],
  ["SceneCapture2D", "An Unreal actor or component that renders a view into a render target."],
  ["Game Viewport Only", "The sender source that sends only the rendered game viewport."],
  ["Output options", "How a sender publishes its frames: alpha, format, colour values, size, flip and frame-rate cap (FSpoutSendOptions)."],
  ["Receiver session", "The one shared receive of a sender name inside a game, used by every consumer of that name."],
  ["RHI", "Rendering Hardware Interface, Unreal's graphics API abstraction."],
  ["D3D12, D3D11", "DirectX 12 (Unreal's renderer, required) and DirectX 11 (Spout's shared textures)."],
  ["Shared texture", "A GPU texture exposed through a shared handle so another process can read it."]
];
