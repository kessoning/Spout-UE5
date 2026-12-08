# Blueprint API Reference

All Blueprint nodes are static functions on `USpoutBPFunctionLibrary` (category `Spout`). The
C++ signatures below are the source of truth. Pin names in Blueprint match the parameter names.

`CloseAllStreams()` exists in the class for the plugin's own use but is not a Blueprint function and is not callable
from Blueprints.

## Summary

| Node | Returns | Category |
|---|---|---|
| Spout Sender | `bool` | Spout |
| Spout Sender With Options | `bool` | Spout |
| Close Sender | `void` | Spout |
| Set Spout Frame Data | `bool` | Spout |
| Get Spout Frame Data | `bool` | Spout |
| Get Spout Camera Data | `bool` | Spout |
| Parse Spout Camera Data | `bool` (pure) | Spout |
| Spout Receiver With Material | `bool` | Spout |
| Spout Receiver | `bool` | Spout |
| Release Receiver Material Binding | `bool` | Spout |
| Set Spout Receiver Wait For Sender Sync | `void` | Spout |
| Close Receiver | `void` | Spout |
| Get Spout Stream Status | `FSpoutStreamStatus` | Spout |
| Get Spout Runtime Status | `FSpoutRuntimeStatus` | Spout |
| Spout Info (deprecated) | `bool` | Spout |
| Get Sender Info (deprecated) | `bool` | Spout |
| Set Max Senders | `int32` | Spout |
| Get Max Senders (deprecated) | `void` | Spout |
| Get Max Spout Senders | `int32` (pure) | Spout |
| List Spout Senders | `bool` | Spout |
| Get Spout Receiver Session Info | `FSpoutReceiverSessionInfo` (pure) | Spout |
| Create Texture Render Target 2D | `UTextureRenderTarget2D*` | Spout |

---

## Spout Sender

```cpp
static bool SpoutSender(FName SpoutName,
                        ESpoutSendTextureFrom SendTextureFrom,
                        UTextureRenderTarget2D* TextureRenderTarget2D);
```

Publishes a texture to Spout. The GPU copy runs on the render thread and does not stall the
game thread.

- Inputs: `SpoutName` (stream name); `SendTextureFrom` (`GameViewport`, `TextureRenderTarget2D` or
  `GameViewportOnly`); `TextureRenderTarget2D` (required for the render-target source, ignored for the two viewport
  sources).
- Returns: `true` if the send was accepted or queued, `false` on invalid input (for example a
  null render target, no game viewport, or Spout unavailable). `GameViewportOnly` also returns `false` when the
  game viewport's on-screen rectangle cannot be resolved, for example outside Play in the editor. This node never
  sends the level editor's viewport; only a Spout Sender actor with Send In Editor does (below).
- Call it: every frame on Tick or on a timer, continuously, to request continuous frame updates.
- Common mistakes: leaving the render target empty while using the TextureRenderTarget2D source;
  calling it once instead of continuously; using a name that does not match the receiver.
- `Camera` (since 2.0) is refused with `false` and a throttled warning: it is a source of the Spout Sender actor
  and the Spout Camera Sender component (below), and a node call names no camera.

## Spout Sender With Options

```cpp
static bool SpoutSenderWithOptions(FName SpoutName,
                                   ESpoutSendTextureFrom SendTextureFrom,
                                   UTextureRenderTarget2D* TextureRenderTarget2D,
                                   const FSpoutSendOptions& Options);
```

Since 2.0. Spout Sender with output options: alpha, published format, colour values, size, vertical flip and a
frame-rate cap, and the frame sync signal ([FSpoutSendOptions](#struct-fspoutsendoptions)). Everything else is as
Spout Sender. Leave Options unconnected, or use Make Spout Send Options with its defaults, and it is exactly Spout
Sender; changing a picture option adds one GPU pass per published frame for this name. See the [sender guide](https://github.com/kessoning/Spout-UE5/blob/main/Docs/SENDER.md#output-options-since-20).

- Returns: as Spout Sender. A frame the frame-rate cap skips returns `true` with nothing queued, and receivers keep
  the last frame.
- Changing the options of a running name takes effect on the next published frame. A `GameViewport` (whole window)
  name whose options start or stop changing its frames is closed and published again, so a receiver sees it restart
  once.

## Close Sender

```cpp
static void CloseSender(FName SpoutName);
```

Removes the sender with this name and releases its shared handle. Scoped to the sender entry
only, so a receiver using the same name is unaffected.

- Call it: when you want to stop publishing a stream.

## Set Spout Frame Data

```cpp
static bool SetSpoutFrameData(FName SpoutName, const FString& Text, int32 BufferSize = 4096);
```

Since 2.0. Sets a text that the sender of this name publishes with its frames, for receivers to read beside the
picture: a frame number, a timecode, camera values as JSON, anything that describes the frame. Any receiver of the
stream can read it, in this game with [Get Spout Frame Data](#get-spout-frame-data) or in another Spout application
through the Spout SDK's memory buffer (`ReadMemoryBuffer`).

- Call it before the Spout Sender call of the frame it belongs to. Every later frame of the name carries the same
  text until it is set again; set an empty text to clear it.
- `BufferSize` (advanced pin) is the most bytes the text may take, as UTF-8: 4096 by default, between 64 bytes and
  1 MB. It is fixed when the first frame with data is published; to change it, close the sender.
- Returns `false`, with a warning in the log, when the text takes more bytes than the buffer: the text is not cut and
  the previous one stays. Also `false` for an empty name.
- The text is written only when it changed, before the frame is published. If another application is reading the
  buffer at that moment the write is tried again with the next frame rather than waiting.
- Closing the sender removes its text.

## Get Spout Frame Data

```cpp
static bool GetSpoutFrameData(FName SpoutName, FString& Text);
```

Since 2.0. Reads the text that the sender of this name publishes with its frames, from this game (Set Spout Frame
Data) or from another Spout application that writes the Spout SDK's memory buffer (`WriteMemoryBuffer`).

- Returns `true` with the text while the sender runs and publishes data. `false` with an empty text when it does not:
  the sender is not running, or publishes no data. A sender that starts publishing data is found within half a
  second.
- Call it after the receive of the same frame: the text belongs to the frame most recently published, which is the
  frame a receive returns.
- It does not need a receiver: reading the text of a sender does not receive its picture.

## Get Spout Camera Data

```cpp
static bool GetSpoutCameraData(FName SpoutName, FSpoutCameraData& CameraData);
```

Since 2.0. Reads the view a camera sender rendered its latest frame with, when that sender publishes it (Publish
Camera Data on the [Spout Sender actor](#spout-sender-aspoutsenderactor) with Send From Camera, or on the
[Spout Camera Sender](#spout-camera-sender-uspoutcamerasendercomponent)). Use it to drive a matching camera, a
projection or an overlay in the receiving game.

- Returns `true` with the record while the sender runs and publishes one. `false`, with `CameraData` unchanged, when
  it does not, or when its frame data is another text.
- Reads the same buffer as [Get Spout Frame Data](#get-spout-frame-data), with the same timing: call it after the
  receive of the frame, and a sender that starts publishing is found within half a second.
- See [Struct: FSpoutCameraData](#struct-fspoutcameradata) for the fields.

## Parse Spout Camera Data

```cpp
static bool ParseSpoutCameraData(const FString& Text, FSpoutCameraData& CameraData);
```

Since 2.0. Reads a camera record from a text, for example one Get Spout Frame Data returned or one saved earlier.
Returns `false`, with `CameraData` unchanged, when the text is not a camera record. Pure: it has no execution pins.

## Spout Receiver With Material (recommended for Blueprint)

```cpp
static bool SpoutReceiverWithMaterial(FName SpoutName, UMaterialInstanceDynamic* ConsumerMaterial,
    FName TextureParameterName, UTexture2D*& OutTexture,
    UTextureRenderTarget2D* OptionalOutputRenderTarget = nullptr,
    ESpoutColorSpace ColorSpace = ESpoutColorSpace::Auto,
    bool bAsyncReceive = true,
    ESpoutReceiveAlpha Alpha = ESpoutReceiveAlpha::Use);
static bool ReleaseReceiverMaterialBinding(FName SpoutName,
    UMaterialInstanceDynamic* ConsumerMaterial, FName TextureParameterName);
```

Create a MID once with Unreal's Create Dynamic Material Instance node, retain it in a variable,
and pass that variable to `ConsumerMaterial` on each receive. This is a real input pin and the
receiver allocates no material. Null supports texture-only use. Return true means the request was
accepted; native opening and copying still happen later on the render thread.

One texture is shared per sender name. Optional targets catch up independently from the last
completed image, including late attachment and resource recreation while the sender is paused.
Unchanged targets skip repeat copies. Same-name consumers must agree on resolved color space
(`Auto` and `Linear` resolve alike on 10-bit and float senders; `SRGB` on a 10-bit sender differs
from both); conflicting calls return false without changing the existing output. Close the receiver before
changing interpretation, or let a source pixel-format change establish a new interpretation.
The advanced `Async Receive` input (`bAsyncReceive`, default true) follows the same per-name rule;
see [Async Receive](#async-receive). So does the advanced `Alpha` input (since 2.0; `Use`, `Ignore` or
`Invert`, see [ESpoutReceiveAlpha](#espoutreceivealpha)): a call asking for another Alpha than the session's is
refused as `AlphaConflict` until Close Receiver.

`ReleaseReceiverMaterialBinding` removes one MID/parameter binding and keeps the receiver open.
It restores the previous texture (or the engine default) only while the parameter still points
to that receiver's image. Later manual edits and bindings to other sender names are preserved.
Keep the caller-created MID alive yourself. Close the shared receiver when no consumers need it.

## Spout Receiver (existing signature)

```cpp
static bool SpoutReceiver(const FName SpoutName,
                          UMaterialInterface* InputMaterial,
                          FName TextureParameterName,
                          UMaterialInstanceDynamic*& OutMat,
                          UTexture2D*& OutTexture,
                          UTextureRenderTarget2D* OptionalOutputRenderTarget = nullptr,
                          ESpoutColorSpace ColorSpace = ESpoutColorSpace::Auto,
                          bool bAsyncReceive = true,
                          ESpoutReceiveAlpha Alpha = ESpoutReceiveAlpha::Use);
```

Receives a stream and updates the outputs. `OptionalOutputRenderTarget`, `ColorSpace`,
`Async Receive` (`bAsyncReceive`, on by default) and `Alpha` (since 2.0, `Use` by default) are advanced-display pins
(hidden until expanded). `Alpha` `Ignore` makes each received frame opaque and `Invert` turns its alpha into 1 - alpha,
in the received texture and the output render target; it belongs to the session like the colour space.

- Inputs: `SpoutName` (must match the sender); `InputMaterial` (optional base material to create
  a dynamic instance from); `TextureParameterName` (texture parameter to bind, defaults to
  `SpoutTexture` when empty); `OptionalOutputRenderTarget` (optional render target to also copy
  the frame into); `ColorSpace` (how the received bytes are interpreted — see
  [ESpoutColorSpace](#espoutcolorspace) below).
- `OptionalOutputRenderTarget` must match the received texture's pixel format exactly and be
  single-sampled. That is the incoming frame's format, except with `ColorSpace` = `SRGB` on a
  10-bit sender, where the received texture is the decoded 16-bit float one and the target must
  be RGBA16f (`PF_FloatRGBA`). A mismatched target is excluded from the copy and left completely untouched,
  and the mismatch is logged; the call still succeeds and `OutTexture` still updates. A size
  mismatch is recoverable: the target is resized to the incoming frame automatically. Resizing
  clears the target to its Clear Color; if the transfer in that call is skipped because the
  sender is still busy after the access wait (`r.Spout.AccessWaitMs`, default 2 ms per attempt),
  the target shows its clear colour until the next successful transfer.
- Outputs: `OutMat` (dynamic material instance, created on first call when `InputMaterial` is
  set); `OutTexture` (transient texture updated from the stream).
- Ownership: `OutMat` and `OutTexture` are **outputs, not ownership**. The received texture
  belongs to the plugin, which keeps it alive for as long as the receiver is open. Keep the
  values this node returns and hand them to Close Receiver. C++ callers can reuse `OutMat` by
  reference; Blueprint has an output pin, so use the explicit material-input node above on Tick.
  They are only assigned on success and are deliberately left untouched on failure, so a
  temporary sender dropout does not orphan anything.
- Sessions: there is one receiver session per sender name. Every graph receiving the same name
  shares that one texture, but each gets its own material instance created from its own
  `InputMaterial`.
- Returns: `true` if the named sender was found and a receive was enqueued, `false` otherwise.
- Call it: on Tick or a timer. Upstream frames are consumed once; each optional target catches
  up independently. The same color-space and material-binding rules as the new node apply.
- Common mistakes: not validating `OutMat`/`OutTexture` before use; a texture parameter name
  that does not exist in the material; a name mismatch with the sender.

## Async Receive

`Async Receive` is an advanced input of both receive nodes (`bAsyncReceive`, default true) and a
checkbox of the shipped receiver example, on by default. It moves receive work off the render
thread: a worker thread takes the sender's texture and waits for the copy, and the render thread
only queues a copy of the newest completed image. Turn it off for the synchronous receive, where the
render thread waits for each copy. Its measured differences from the synchronous receive, and their
limits, are in [limitations](LIMITATIONS.md#async-receive-the-default). Until the end of October
2026 it was an opt-in beta named `Async Receive (Beta)`, off by default.

- **Default:** on, for new nodes, C++ callers that leave the argument out, and the example actor.
- **Existing graphs:** when a graph loads, a node's input left at the earlier default (off) takes the
  new default (on); a checked input and a connected input are kept; a node saved before the input
  existed gets it at its default (on). Unreal saves no difference between a box left unchecked and
  one unchecked on purpose. To keep a receiver synchronous, uncheck the box again or connect a value.
  The plugin does not modify assets.
- **Scope: one sender name.** There is one receiver session per name, shared by every graph that
  receives it, and the receive mode belongs to that session. Two different names can use different
  modes at the same time; changing or closing one never touches another, and the sender role of a
  name is not affected.
- **Who decides:** the first accepted receive for a name decides the mode of that session. Every
  later call for the same name, through either node, must ask for the same mode. A call asking for
  the other mode is refused: it returns false, leaves its outputs untouched, and logs a throttled
  warning. The open session and its other consumers keep running exactly as before. A refused call
  never switches the session, so contradictory calls in any order or frequency cannot make it
  oscillate or follow the last caller.
- **Changing it:** close the receiver (Close Receiver, which closes the session for every graph using
  the name) and receive again. A new session takes the mode of its first accepted call. The plugin
  never switches or reopens a session on its own while it is in use. In the example actor, change
  the checkbox before Play. A change made while playing is refused (and logged) until the receiver
  closes, which the example does at the end of Play; the next Play uses the new value.
- **Fallback:** a session that asked for it but cannot use it runs synchronously and keeps
  delivering frames. That happens for senders whose format is not BGRA8 or RGBA8 (so a 10-bit
  sender received with Color Space `SRGB` is decoded on the synchronous path), when the worker's
  device or resources cannot be created, and after a worker failure. The reason is logged once and
  reported in the status (below). A later sender size, format or handle is tried again.
- **CPU readback:** while `r.Spout.GPUReceiver` is 0, a session that asked for it uses the CPU
  readback path instead (no worker), and the status says so; at 1 it starts its worker again, or
  reports again why it cannot.
- **Status:** `GetSpoutStreamStatus(Name, Receiver)` reports `RequestedReceiveMode` (what the session
  was opened with), `EffectiveReceiveMode` (what the most recent receive actually used; synchronous
  until the worker runs) and `ReceiveModeNote` (why a session that asked for it runs synchronously).
  A requested mode is never reported as the effective one on its own.
- **Example actor:** `BP_SpoutReceiverExample` has an instance-editable **Async Receive**
  checkbox under **Spout**, on by default; a value that differs from that default is saved with the
  actor. It is wired to this input. Two example actors with the same Spout Name must use the same
  value. Its variable keeps its earlier name, `AsyncReceiveBeta`, so that saved values stay attached.
  Since 1.1.0 the example also has an editable **Spout Name** (default `UESpout_Test_Example`, the
  sender example's name; it used to receive a fixed `Spout`) and an optional **Output Render
  Target**, empty by default, and it shows the stream through the unlit `M_SpoutDisplayUnlit`.
- **Console variables:** no console variable selects the receive mode; the old
  `r.Spout.AsyncReceive` has been removed.
  `r.Spout.AsyncReceive.GpuPriority` (default 0) remains a diagnostic for Async Receive sessions.

---

## Set Spout Receiver Wait For Sender Sync

```cpp
static void SetSpoutReceiverWaitForSenderSync(FName SpoutName, bool bWait);
```

Since 2.0. Makes the [asynchronous receive](#async-receive) of this name take each frame as soon as the sender signals
that it published it, instead of looking for a new frame every quarter of a millisecond. The sender must signal frame
sync: [Signal Frame Sync](#struct-fspoutsendoptions) in this plugin, or `SetFrameSync` in an application built with
the Spout SDK.

- Call it once, before or after the first receive; it lasts until the receiver of the name is closed.
- Without signals the receiver still looks for a new frame every 2 ms, so a sender that does not signal is still
  received, only less promptly than without this setting.
- Several receivers of one sender: each signal wakes one of them; the others take the frame at their next 2 ms check.
- The synchronous receive does not wait: it takes the newest frame when it runs.

---

## Close Receiver

```cpp
static void CloseReceiver(FName SpoutName,
                          UTexture2D*& ReceivedTexture,
                          UMaterialInstanceDynamic*& ReceivedMaterial);
```

Tears down a receiver started with Spout Receiver: cancels any receive still queued for that
name, drops the registry entry, restores parameters still owned by this receiver,
and releases the plugin's ownership of the received texture so the engine
collects it normally.

- Inputs: `SpoutName` (the receiver to close); `ReceivedTexture` and `ReceivedMaterial`, passed
  by reference and cleared on success.
- The **name** decides what is released, not the pointers. Pass back the `OutTexture` and
  `OutMat` you got from Spout Receiver and both are cleared. Pass anything else and it is left
  exactly as it was, with a warning: this node will not destroy a texture it did not create, so
  a wrong pointer can no longer take out another receiver's texture.
- Sessions: there is one receiver session per sender name, so this closes it for **every** graph
  receiving that name. Those graphs get a fresh texture on their next Spout Receiver call.
  References you handed the old texture to (a UMG image, another material) keep the old one and
  stop updating, so read Out Texture again after a close.
- Memory: the released texture keeps its share of `r.Spout.MaxRetainedMiB` until Unreal
  garbage-collects it, even when nothing references it any more. Closing and reopening receivers
  rapidly can exhaust the budget between collections, after which new outputs are refused; see
  [limitations](LIMITATIONS.md).
- Call it: when a receiver is no longer needed, to avoid per-name resource growth.

## Spout Info

```cpp
static bool SpoutInfo(TArray<FSenderStruct>& Senders);
```

Deprecated in 2.0: use [List Spout Senders](#list-spout-senders), which also reports each sender's format, whether
it is published by this game and whether it can be received. The node still works and shows a deprecation warning
when a Blueprint that uses it is compiled.

Fills an array with one entry per active sender in the Spout registry. For each entry only
`Name`, `Width`, `Height`, and `bIsAlive` (set to true) are populated. The other `FSenderStruct`
fields are left at their defaults.

- Returns: `true` if the registry was queried, `false` if Spout is unavailable.
- Call it: for discovery and debugging, for example to populate a dropdown of available senders.

## Get Sender Info

```cpp
static bool GetSenderInfo(FName SpoutName, FSenderStruct& OutSenderStruct);
```

Deprecated in 2.0: use [List Spout Senders](#list-spout-senders) and look for the name in its result. The node still
works and shows a deprecation warning when a Blueprint that uses it is compiled.

Looks up one sender by name and fills `Name`, `Width`, `Height`, and `bIsAlive`.

- Returns: `true` if the sender exists, `false` otherwise.

## Set Max Senders

```cpp
static int32 SetMaxSenders(int32 Max);
```

Sets the maximum number of senders Spout's shared registry tracks and returns the limit that is
actually in effect afterwards. It does not echo the requested value back.

- Returns: the effective limit, read back from Spout after the change. Returns `0` when nothing
  was changed: either the requested value was outside the accepted range (1–1024) or Spout is
  unavailable.

## Get Max Senders

```cpp
static void GetMaxSenders(int32& Max);
```

Deprecated in 2.0: use [Get Max Spout Senders](#get-max-spout-senders), the pure node that returns the same value.
The node still works and shows a deprecation warning when a Blueprint that uses it is compiled.

Reads the current maximum sender count into `Max`. `0` when Spout is unavailable.

## Get Max Spout Senders

```cpp
static int32 GetMaxSpoutSenders();
```

The maximum number of senders Spout's shared registry tracks, as a pure node: no execution pins are needed. `0`
when Spout is unavailable. Replaces Get Max Senders.

## List Spout Senders

```cpp
static bool ListSpoutSenders(TArray<FSpoutSenderInfo>& Senders);
```

Lists the Spout senders running on this machine, with what is known about each (`FSpoutSenderInfo`):

- `Name`, `Width`, `Height`.
- `Format` (`BGRA8`, `RGBA8`, `RGB10A2`, `RGBA16F`, `RGBA16`, `RGBA32F`, or the DirectX name of another
  format) and `BitsPerChannel` (8, 10, 16, 32, or 0 for another format).
- `SourceApplication`: the executable file name of the application that publishes it, as Spout records it.
- `bFromThisGame`: this game publishes it.
- `Gpu`: `SameAsUnreal`, `Other` (with `OtherGpuName`), or `Unknown`. A sender whose texture is on another
  graphics card cannot be received by Unreal: Spout shares textures on one GPU only.

`Senders` is emptied first; entries that vanish while the list is read are skipped. Returns `false` when the list
could not be read. Spout records no frame rate for a sender; for a sender this game receives, the frames that
arrive are counted in `GetSpoutStreamStatus`.

## Get Spout Receiver Session Info

```cpp
static FSpoutReceiverSessionInfo GetSpoutReceiverSessionInfo(FName SpoutName);
```

A pure node describing the receiver session of a name and the outcome of the last receive call for it, from any
caller (Spout Receiver, Spout Receiver With Material, a Spout Receiver actor). Use it to show why a receiver stays
black.

- `bSessionOpen`, and the session's `ReceiveMode`, `ColorSpace` and `Alpha` (fixed by its first accepted receive).
- `ReceiverActors` (Spout Receiver actors using it) and `bUsedByBlueprintOrCode`.
- `bHasLastResult`, `LastResult` (`ESpoutReceiveResult`) and `LastResultText`, the outcome in words naming the
  setting to change. Among the outcomes:
  - `StreamQueueFull`: the stream already has `r.Spout.MaxPendingPerStream` receive calls this frame (4 by
    default). Each consumer makes one, so a fifth consumer of one stream is refused until the limit is raised
    (Project Settings > Plugins > Spout). It is also logged once in a while.
  - `OtherGpu`: the sender's texture is on another graphics card than Unreal's.
  - `AlphaConflict` (since 2.0): the call asked for another Alpha than the session's, fixed until Close Receiver.

## Create Texture Render Target 2D

```cpp
static UTextureRenderTarget2D* CreateTextureRenderTarget2D(int32 Width = 1024,
                                                           int32 Height = 768,
                                                           EPixelFormat Format = EPixelFormat::PF_B8G8R8A8,
                                                           bool bForceLinearGamma = true);
```

Convenience factory that creates a render target at runtime, sets wrap addressing on both axes,
and initializes its resource. Useful when you want to generate a sender or receiver target from
Blueprint instead of an asset.

- Returns: the new `UTextureRenderTarget2D`, or `null` for invalid dimensions or for a pixel
  format the plugin cannot share (supported: `PF_B8G8R8A8`, `PF_R8G8B8A8`, `PF_A2B10G10R10`,
  `PF_FloatRGBA`).
- Ownership: the result is **not** rooted. Keep a reference to it exactly as you would with the
  engine's own Create Render Target 2D node, or it will be garbage collected.
- `bForceLinearGamma` decides what the render target's 8-bit bytes contain. The sender copies the
  bytes unchanged and publishes the plain `_UNORM` format either way (it never publishes
  `_UNORM_SRGB`, which Spout's OpenGL receivers refuse):
  - `true` (default): the render target stores linear values. A receiver on `Auto` assumes 8-bit
    `_UNORM` is sRGB-encoded, so set that receiver's Color Space to `Linear`.
  - `false`: the render target stores sRGB-encoded bytes, the Spout convention for 8-bit video, so
    a receiver on `Auto` (or another application following the convention) is already correct.
- Keeping the bytes unchanged does not keep the sRGB format tag: both settings publish plain
  `_UNORM`, so a receiving application cannot tell the source's colour intent from the format.
  `_UNORM` does not mean the bytes are linear; the bytes plus the configuration on both ends decide
  it. `bForceLinearGamma` concerns 8-bit targets only: 10-bit and float render targets have no
  sRGB form, store linear values and are sent unchanged. A 10-bit format alone does not mean
  linear, though: the viewport sender publishes Unreal's 10-bit back buffer, which holds display
  (sRGB-encoded) values; see [ESpoutColorSpace](#espoutcolorspace).

---

## Placeable actors: Spout Sender and Spout Receiver

Two actors in the Place Actors panel (category **Spout**) that send and receive while the game plays, with no
Blueprint, and, since 1.1.0, also while the level is edited (Send In Editor, Receive In Editor). They call the
functions above; everything here can also be read and set from Blueprint. Since 2.0 a component, the Spout Camera
Sender, sends a camera's view the same way (below).

**Streams in the editor.** Send In Editor and Receive In Editor are off by default and work only while Project
Settings > Plugins > Spout > Startup Policy is **Editor and Play** (otherwise Status says so). Unreal updates the
level in the editor only while a level viewport is Realtime: without one, the editor streams pause, Status starts
with "Paused: no level viewport is Realtime" and the Output Log says it once; Ctrl+R in the viewport resumes them.
They also pause while Unreal is in the background with Editor Preferences > General > Performance > Use Less CPU when
in Background on (Unreal's default); Status then starts with "Paused: Unreal is in the background" and
names that setting.
When Play starts, Play's copy of a sender takes the name over and the editor's sender continues when Play ends; Play's
copy of a receiver shares the editor receiver's stream. Closing a level closes the streams its actors used.

### Spout Sender (`ASpoutSenderActor`)

| Details setting | Default | Same as |
|---|---|---|
| Enabled | on | (actor) - off stops and closes the stream at once |
| Spout Name | unique per placement (`UE Spout Sender`, `UE Spout Sender 2`, ...) | Spout Sender: Spout Name |
| Send From | Game Viewport Only | Spout Sender: Send Texture From |
| Texture Render Target (shown for the render-target mode) | none | Spout Sender: Texture Render Target 2D |
| Send In Editor | off | (actor) - also send while the level is edited (above). In the editor, Game Viewport Only sends the level editor's active viewport and Game Viewport (Whole Window) the level editor's window |
| Paused (since 2.0) | off | (actor) - keeps the name published but sends no new frames; receivers keep the last one |
| Output Options (since 2.0): Alpha, Publish As, Color, Output Size, Flip Vertically, Max Frame Rate | the defaults of [FSpoutSendOptions](#struct-fspoutsendoptions); Alpha is Auto for a sender placed or spawned since 2.0 whose Blueprint class or template leaves it at Unchanged | Spout Sender With Options: Options |
| Camera, Camera Resolution (1920x1080), Match Camera Aspect Ratio (on), Camera Show Only Actors, Camera Hidden Actors (shown for Send From Camera, since 2.0) | - | (actor) - the camera sent and how it is rendered (see the Spout Camera Sender) |
| Publish Camera Data (shown for Send From Camera, since 2.0) | off | (actor) - each frame carries the view it was rendered with, read by [Get Spout Camera Data](#get-spout-camera-data) |
| Status, Publishing (read-only, Play, and in the editor with Send In Editor) | - | Get Spout Stream Status |

- Sends every frame while playing (Tick, after the frame's game work), and in the editor with Send In Editor; stops
  on Enabled off, on removal and at the end of Play (Close Sender for its own name only).
- Render-target mode without a target: nothing is sent, never another source. Status, one log warning and a Map Check
  error say so.
- One name, one source: it does not start on a name another sender actor, a Blueprint or C++ sender of this game, or
  another application already publishes (Status says which). It checks when it starts; a Blueprint that starts sending
  the same name later is not detected, and the actor's close would end that stream too.
- Status separates a request the plugin accepted from frames actually published (Publishing is true only while the
  published frame count advances).
- Blueprint: Set Enabled, Set Spout Name, Set Source, Set Paused (they apply immediately), Set Send Options and Set Camera
  (from the next frame). Use Enabled rather than toggling tick.
- Send From Camera without a camera, or with an actor that has no camera component: nothing is sent; Status, one log
  warning and a Map Check error say so.

### Spout Camera Sender (`USpoutCameraSenderComponent`)

Since 2.0. A component (Add > Spout Camera Sender) for a camera actor, or any actor or Blueprint with a camera
component: it sends that camera's view by itself. It is a Scene Capture 2D that follows the camera every frame
(location, rotation, field of view from a Cine Camera's filmback and focal length, orthographic width, post-process
settings with focus and depth of field) and renders into its own 16-bit float render target, Final Color (with tone
curve). Its Scene Capture settings (Show Only and Hidden actors, show flags) apply.

| Details setting | Default | Notes |
|---|---|---|
| Enabled | on | off stops and closes the stream at once |
| Spout Name | `UE Spout Camera`, made unique in the level | |
| Camera | empty: the camera of the component's actor | another actor with a camera component |
| Resolution | 1920x1080 | the width and height rendered |
| Match Camera Aspect Ratio | on | the height is the width divided by the camera's aspect ratio |
| Paused, Send In Editor | off | as on the Spout Sender actor |
| Publish Camera Data | off | each frame carries the view it was rendered with, read by [Get Spout Camera Data](#get-spout-camera-data) |
| Output Options | Alpha Auto, the rest at their defaults | Publish As Same As Source publishes 8-bit display values (what the viewport shows); 16-bit Float publishes the linear values |
| Status, Publishing (read-only) | - | as on the Spout Sender actor |

- It claims its name, hands it to Play, pauses with the level viewport and reports Status exactly as the Spout Sender
  actor does.
- The scene is rendered once more for it, at its Resolution, only for the frames it publishes (Max Frame Rate renders
  less often).
- Blueprint: Set Enabled, Set Spout Name, Set Paused; Get Camera Render Target returns the render target it renders
  into.

### Spout Receiver (`ASpoutReceiverActor`)

| Details setting | Default | Same as |
|---|---|---|
| Enabled | on | (actor) - off releases this actor's use of the stream at once |
| Sender Name | empty: connect to a sender of another application | Spout Receiver: Spout Name |
| Choose Running Sender (editor) | - | List Spout Senders (fills Sender Name; shows each sender's size and format and marks senders on another GPU) |
| Receive In Editor | off | (actor) - also receive, and show the screen, while the level is edited (above) |
| Color Space | Auto | Color Space |
| Alpha (since 2.0) | Use | Alpha |
| Async Receive (advanced) | on | Async Receive |
| Output Render Target | none | Optional Output Render Target |
| Show Display, Display Height (180 cm), Keep Aspect Ratio, When Sender Is Lost (Hold Last Frame), Brightness | - | (actor screen) |
| Display Material (advanced) | `M_SpoutDisplayUnlit` | Input Material / Consumer Material |
| Texture Parameter Name (advanced) | `SpoutTexture` | Texture Parameter Name |
| State, Status, Connected Sender Name, Received Size, Applied Settings (read-only, Play, and in the editor with Receive In Editor) | - | Get Spout Stream Status |

- The two Blueprint receive variants become one setting: the actor creates one material instance from Display
  Material when play starts (and again only if that setting changes) and binds it the way Spout Receiver With
  Material does. Out Mat and Out Texture are available as Get Display Material Instance and Get Received Texture.
- Sender Name empty: Spout's active sender if another application publishes it, otherwise the first sender of another
  application; this game's own senders are never chosen automatically. The chosen name is kept until Sender Name
  changes or Play ends. A typed name may be one of this game's senders.
- State: Waiting (no sender yet, or the sender stopped; retried quietly), Request Accepted (accepted, no frame yet, or
  no new frame for a second), Receiving (the received frame count advances), Refused (a configuration problem; Status
  says what to change, logged once, retried every 2 s).
- Sender lost: the screen holds the last frame (or shows No-Signal), the actor waits for the same sender and resumes
  when it returns. Resolution or format changes: the screen follows the new aspect ratio.
- Color Space, Alpha and Async Receive belong to the stream, shared by all its consumers. If another consumer opened it with
  other settings, the actor joins with the settings in effect and Status says yours were not applied (also while its
  own receive is refused for another reason, such as the consumer limit). If the actor is
  the stream's only user, changing them reopens the stream (a frame or two of No-Signal).
- Output Render Target: used only when its format matches the stream (RGBA8 for 8-bit, RGB10A2 for 10-bit with Auto,
  RGBA16f for 10-bit with sRGB and float streams) and Auto Generate Mips is off; otherwise Status names the format it
  needs. Replacing it during Play releases only this actor's use of the old target.
- Ownership: disabling or removing a receiver releases only its material binding and its use of its output target.
  The stream closes only when no other actor uses it and no Blueprint or C++ caller received it since it opened; a
  Blueprint caller's stream is left for its Close Receiver or the end of Play. Close Receiver in a Blueprint still
  closes the stream for everyone; actors using it reopen it on their next frame and show the No-Signal color until the
  reopened stream's first frame (State Request Accepted, then Receiving).
- Blueprint: Set Enabled, Set Sender Name, Set Output Render Target.
- Plugin-wide controls (`r.Spout.*`, Set Max Senders) are not per-actor settings.

## Enums

### ESpoutType

| Value | Meaning |
|---|---|
| `Sender` | Publishes a shared texture to other Spout clients. |
| `Receiver` | Consumes a shared texture from another Spout client. |

### ESpoutSendTextureFrom

| Value | Meaning |
|---|---|
| `GameViewport` (0), shown as "Game Viewport (Whole Window)" | Uses the whole back buffer of the window that shows the game viewport. In Play In Editor that is the whole editor window. |
| `TextureRenderTarget2D` (1) | Uses a user-provided `UTextureRenderTarget2D`. |
| `GameViewportOnly` (2), shown as "Game Viewport Only" | Uses only the game viewport's rectangle of that back buffer, copied on the GPU: no editor toolbars or panels in Play In Editor; the scene, HUD and UMG widgets on the viewport are included. Sends only while the game is running. |
| `Camera` (3, since 2.0) | A camera's view, rendered for the stream: a source of the Spout Sender actor (Send From) and of the Spout Camera Sender component. The Spout Sender nodes refuse it. |

`GameViewportOnly` was appended: the existing numeric values are unchanged. The display name of `GameViewport` changed,
to tell it apart from the new value.

The Spout Sender node's `Send Texture From` pin defaults to `GameViewportOnly`. Migration: when an existing node is
reconstructed (for example when its Blueprint is loaded in the editor), Unreal compares the pin's saved value with
its autogenerated default and does not track whether the value was selected explicitly. Existing unconnected pins
holding the old default, `GameViewport`, take the new default, `GameViewportOnly`, even if `GameViewport` was
selected explicitly. Existing `TextureRenderTarget2D` selections and connected inputs remain intact. To retain
whole-window capture, select `GameViewport` (Game Viewport (Whole Window)) after upgrading and save the Blueprint.

### ESpoutColorSpace

How the Spout Receiver node interprets the received bytes.

| Value | Meaning |
|---|---|
| `Auto` | Follows the format convention: 8-bit frames (`_UNORM` or `_UNORM_SRGB`) decode as sRGB, 10-bit and 16-bit float frames are read as linear. Right for 8-bit video and for 10-bit and float render targets. Spout carries no colour information, so Auto cannot recognise a 10-bit stream of display values, such as an Unreal viewport stream with the default back buffer: on Auto it looks too bright. Use `SRGB` for it. |
| `SRGB` | Decodes sRGB-encoded values. On an 8-bit frame the texture sampler decodes them. On a 10-bit frame each frame is decoded once into a linear 16-bit float texture (`PF_FloatRGBA`): the exact sRGB transfer function (IEC 61966-2-1) per colour channel, computed in 32-bit float, alpha copied unchanged, one texel per pixel (no filtering, scaling or flip), in the same render command as the receive. Use it for an Unreal viewport stream. Requesting it for a 16-bit float frame fails the call with a logged diagnostic rather than being silently ignored. It is not an HDR decode: PQ and scRGB back buffers are not supported. |
| `Linear` | No decoding. Use when the sender publishes linear or data values in an 8-bit format, such as a render target created with Force Linear Gamma. The format cannot say so: such a sender publishes the same `_UNORM` format as an sRGB one. |

### ESpoutReceiveMode

How a receiver session moves frames, as reported by `GetSpoutStreamStatus`. It is chosen through
the `Async Receive` input; see [Async Receive](#async-receive).

| Value | Meaning |
|---|---|
| `Synchronous` | The render thread takes the sender's texture and waits for the copy. Selected by turning Async Receive off. Also what the status reports for a name with no receiver session. |
| `Async` (shown as Async Receive) | Async Receive, the default: a worker thread takes the sender's texture and waits for the copy; the render thread queues a copy of the newest completed image. Called `AsyncBeta` before 2.0; saved Blueprint values and actors load with the new name. C++ code that names `ESpoutReceiveMode::AsyncBeta` must use `ESpoutReceiveMode::Async`. |

### ESpoutReceiveAlpha

Since 2.0. What a receiver does with the alpha of each received frame (the Alpha input of both receive nodes, the
Spout Receiver actor's Alpha). One per receiver session, like the colour space.

| Value | Meaning |
|---|---|
| `Use` | Alpha as the sender publishes it (the default). |
| `Ignore` | Alpha 1: the received picture is opaque. |
| `Invert` | 1 - alpha, for a sender that publishes inverse opacity (a Scene Capture's). |

## Struct: FSpoutSendOptions

Since 2.0. How a sender publishes its frames: the Options input of Spout Sender With Options, the Output section of
the Spout Sender actor and of the Spout Camera Sender component. Make it with Make Spout Send Options. The defaults
send the source as it is, with no extra work; any other value of the picture fields (all but `bSignalFrameSync`)
adds one GPU pass per published frame for that name.
See the [sender guide](https://github.com/kessoning/Spout-UE5/blob/main/Docs/SENDER.md#output-options-since-20).

| Field | Type | Default | Meaning |
|---|---|---|---|
| `Alpha` | `ESpoutSendAlpha` | `Unchanged` | `Unchanged`; `Opaque` (alpha 1); `Invert` (1 - alpha, for a Scene Capture's inverse opacity); `Premultiply` (colour multiplied by alpha); `Auto` (opaque for viewport and camera sources, unchanged for render targets). |
| `PublishAs` | `ESpoutSendFormat` | `SameAsSource` | `SameAsSource`; `Bgra8` (8-bit BGRA, accepted by every receiver); `Rgba16Float` (16-bit float RGBA). |
| `Color` | `ESpoutSendColor` | `Auto` | `Auto` (8-bit carries sRGB display values, 16-bit float linear values, Same As Source unchanged); `SRGB` (display values, what the viewport shows: linear sources are encoded with the sRGB curve); `Linear` (display sources are decoded). |
| `Size` | `ESpoutSendSize` | `SameAsSource` | `SameAsSource`; `Percentage` (`SizePercentage`, 1 to 400, default 50); `Fixed` (`FixedSize`, default 1920x1080). A reduction is filtered. |
| `bFlipVertically` | `bool` | `false` | Publishes the picture upside down. |
| `MaxFrameRate` | `float` | `0` | The most frames published per second; 0 publishes every frame. Frames may come up to 40% of an interval early, so a game whose frame times jitter does not lose frames to the cap. |
| `bSignalFrameSync` | `bool` | `false` | Since 2.0 (advanced). Signals the Spout SDK's frame sync event after each published frame, so receivers that wait for it take the frame at once. Adds no GPU pass. |

A source holds display values when it is a viewport or an 8-bit render target with its sRGB flag (Force Linear
Gamma off), and linear values otherwise (8-bit with Force Linear Gamma, 10-bit, 16-bit float). A camera publishes 8-bit
display values when Publish As is Same As Source.

## Struct: FSpoutCameraData

Since 2.0. The view a camera sender rendered a frame with, read by
[Get Spout Camera Data](#get-spout-camera-data) and [Parse Spout Camera Data](#parse-spout-camera-data). All fields
are read-only in Blueprint.

| Field | Type | Meaning |
|---|---|---|
| `Frame` | `int64` | The sending game's frame number. Increases by one per engine frame; use it to tell frames apart. |
| `Time` | `double` | The sending world's time, in seconds. |
| `Timecode` | `FString` | The engine's timecode for the frame (`hh:mm:ss:ff`), empty when the sending game has none. |
| `TimecodeRate` | `FFrameRate` | The timecode's frame rate; 0/1 without a timecode. |
| `Location` | `FVector` | The camera's world location, in centimetres. |
| `Rotation` | `FRotator` | The camera's world rotation. |
| `FieldOfView` | `float` | The horizontal field of view, in degrees (a Cine Camera's, from its filmback and focal length). |
| `bOrthographic` | `bool` | True for an orthographic camera. |
| `OrthoWidth` | `float` | The orthographic view width, in centimetres. |
| `Width`, `Height` | `int32` | The size of the frame the camera was rendered at. |

The record's text, for reading it in another application, is described in the
[sender guide](https://github.com/kessoning/Spout-UE5/blob/main/Docs/SENDER.md#camera-sender-since-20).

## Struct: FSenderStruct

Lightweight Blueprint data type. Heavy D3D resources are never stored in it.

| Field | Type | Populated by plugin? | Notes |
|---|---|---|---|
| `Name` | `FName` | Yes (Info nodes) | Sender name. |
| `bIsAlive` | `bool` | Yes (Info nodes) | True when the sender was found at query time. |
| `SpoutType` | `ESpoutType` | No | User-settable; defaults to `Sender`. |
| `Width` | `int32` | Yes (Info nodes) | Stream width. |
| `Height` | `int32` | Yes (Info nodes) | Stream height. |
| `TextureColor` | `UTexture2D*` | No | User field; not filled by Info nodes. |
| `MaterialInstanceColor` | `UMaterialInstanceDynamic*` | No | User field. |
| `UserBaseMaterial` | `UMaterialInterface*` | No | User field. |
| `UserTextureParameter` | `FName` | No | Defaults to `SpoutTexture`. |
| `OutputRenderTarget` | `UTextureRenderTarget2D*` | No | Unused by the plugin. Not the same as the Spout Receiver Optional Output Render Target pin. |

Rely only on `Name`, `Width`, `Height`, and `bIsAlive` from the Info nodes. The remaining
fields are available for your own Blueprint use but are not driven by the plugin.

## Operational status

All public functions require the game thread. `GetSpoutStreamStatus(Name, Type)` returns the current
role's active flag, pending commands, accepted queued requests, queue rejections, submitted frames,
access misses (transfers skipped because a peer still held the shared texture after the access
wait, `r.Spout.AccessWaitMs`), native-failure count and last native error. An active role can be awaiting its first
successful transfer; `bHasFrame` means a submitted frame has been recorded, not that a foreign peer
has displayed it. CPU receive uploads may still be queued when submission is recorded. For a
receiver it also reports `RequestedReceiveMode`, `EffectiveReceiveMode` and `ReceiveModeNote`; see
[Async Receive](#async-receive).

`GetSpoutRuntimeStatus()` returns interop availability, active roles, pending/peak commands,
rejected admissions and current/peak/rejected resource reservations. Queries do not initialize the
interop device. Viewport requests coalesce and are not included in non-viewport queue counters.
Closing a role retires its per-stream counters; aggregate counters last for the module lifetime.

Send/receive return false when the operational queue, stream, consumer or memory budget refuses
the request. See [limits and lifetime](LIMITATIONS.md) for the defaults, accounting boundaries,
editor multi-world cleanup behavior and device-loss contract.

## Project Settings: Plugins > Spout

Added in 1.1.0 (`USpoutSettings`, saved in the project's `DefaultEngine.ini`; the values are readable from
Blueprint).

| Setting | Default | What it does |
|---|---|---|
| Startup Policy | Play only | Play only: streams run while the game plays. Editor and Play: Spout Sender and Spout Receiver actors with Send In Editor or Receive In Editor also run while the level is edited |
| Default Sender Name | `UE Spout Sender` | The name a Spout Sender actor gets when it is placed; a number is added when the name is taken. Empty means `UE Spout Sender` |
| Access Wait (ms) | 2 | `r.Spout.AccessWaitMs` |
| Max Active Streams, Max Pending Commands, Max Pending Per Stream, Max Consumers Per Receiver, Max Texture Dimension, Max Frame (MiB), Max Retained (MiB) | as in [limitations](LIMITATIONS.md#operational-limits) | The `r.Spout.*` limits of the same names |

The page sets the console variables at project-setting priority: a value given in a `[ConsoleVariables]` ini section,
on the command line or in the console takes precedence, and the editor logs which variable kept such a value.
