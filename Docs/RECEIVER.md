# Receiver Workflow

The receiver consumes a Spout stream published by any Spout application and exposes it to
Unreal as a texture, an optional dynamic material instance, and an optional render target copy.

Call Spout Receiver continuously (Tick or timer) with a Spout Name that exactly matches the
sender.

## Without a Blueprint: the Spout Receiver actor

Drag **Spout Receiver** from the Place Actors panel (category Spout) into the level and press Play. Its built-in
unlit screen shows a sender of another application, or the one named in Sender Name. Its Details panel has the
settings of the receive nodes plus the screen's. See the README section "Drag-and-drop actors" and
[BLUEPRINT_API.md](BLUEPRINT_API.md#placeable-actors-spout-sender-and-spout-receiver).

**Receiving while you edit the level (since 1.1.0).** Set Edit > Project Settings > Plugins > Spout > Startup Policy
to Editor and Play and turn on the actor's **Receive In Editor**: its screen then shows the stream in the level
viewport without Play. During Play, Play's copy of the actor shares the same stream. The level viewport must be
Realtime (Ctrl+R); without it, receiving pauses and the actor's Status and the Output Log say so. Receiving also
pauses while Unreal is in the background with Editor Preferences > General > Performance > Use Less CPU when in
Background on (Unreal's default); the Status then names that setting, and turning it off keeps the stream running.

The example Blueprint `BP_SpoutReceiverExample` receives `UESpout_Test_Example`, the name the sender example sends, so
the two connect when both are placed and you press Play. Change its **Spout Name** to receive another sender. Its
**Output Render Target** is empty by default; set one only when you need the frame in a render target, in the format
the stream needs (see below).

## Outputs

| Output | Type | Notes |
|---|---|---|
| Out Texture | `UTexture2D*` (by ref) | Transient texture owned by the plugin, created and resized to match the stream, updated each call. |
| Out Mat | `UMaterialInstanceDynamic*` (by ref) | Created from Input Material on first call if Input Material is set, with Out Texture bound to the texture parameter. |
| Optional Output Render Target | `UTextureRenderTarget2D*` (input) | If provided, the received frame is also copied into it. It is resized to match the stream automatically, but its pixel format must match the incoming frame exactly (RGBA16f for a 10-bit sender received with Color Space sRGB) and it must be single-sampled; a mismatched target is left untouched (see below). |

Always validate Out Mat and Out Texture before using them. The function returns false when the
named sender is not currently available, in which case the outputs are not updated.

## Finding and matching senders

- Use [List Spout Senders](BLUEPRINT_API.md#list-spout-senders) to list the running senders with their size,
  format, application and whether they run on Unreal's graphics card ([Spout Info](BLUEPRINT_API.md#spout-info)
  gives names, widths and heights only).
- The Spout Name must match the sender exactly. A mismatch returns no data.
- When a receiver stays black, [Get Spout Receiver Session Info](BLUEPRINT_API.md#get-spout-receiver-session-info)
  gives the outcome of its last receive call and the setting to change. A sender whose texture is on another
  graphics card cannot be received: Spout shares textures on one GPU only, and the log names both GPUs once per
  sender texture.
- The receiver reconnects automatically. When the named sender appears, opens a new shared
  handle, or changes size, the plugin reopens the shared texture and resizes its outputs.

## Receive paths (GPU-direct vs CPU readback)

The receiver has two implementations, selected at runtime by the console variable
`r.Spout.GPUReceiver`:

| Value | Path | Behavior |
|---|---|---|
| `1` (default) | GPU-direct | Opens the sender's shared DX11 texture and copies it into the UE RHI destination on the GPU: by default the plugin's native DX11 device copies it into a plugin-owned slot and Unreal copies the slot into the destination (with the synchronous receive the render thread waits at most 100 ms for the native copy; with Async Receive, the default, a worker thread does the copy and the waiting, see [Async Receive](#async-receive)). No Unreal texture is wrapped for DX11 (see [Limitations](LIMITATIONS.md#interop-path)). No staging texture, no Map/Unmap, no per-frame CPU copy. |
| `0` | Legacy CPU readback | Copies into a CPU-readable staging texture, maps it, and uploads via `FRHICommandList::UpdateTexture2D`. Kept for debugging and parity with older builds. More expensive at high resolution. |

Both paths produce visually identical output. The difference is performance only. Unless you
have a specific reason to use the legacy path, leave the default.

Where to set the CVar:

- In-editor console (per session): `r.Spout.GPUReceiver 0` or `1`.
- `Config/DefaultEngine.ini` under `[SystemSettings]`: `r.Spout.GPUReceiver=1`.
- Launch argument: `-ExecCmds="r.Spout.GPUReceiver 0"`.
- Blueprint: Execute Console Command with `r.Spout.GPUReceiver 0`.

The value is read once per receive call on the game thread, so changes take effect on the next
call with no restart needed.

## Async Receive

Both receive nodes have an advanced **Async Receive** input, and the shipped
`BP_SpoutReceiverExample` has a checkbox of the same name under **Spout** in its Details. It is on
by default. A worker thread takes the sender's texture and waits for the copy, and the render
thread only queues a copy of the newest completed image. Turn it off for the synchronous receive,
where the render thread waits for each copy. The measured differences between the two, and their
limits, are in [limitations](LIMITATIONS.md#async-receive-the-default). Until the end of October
2026 it was an opt-in beta, off by default; a graph saved with its box unchecked takes the new
default when it loads, unless the box is unchecked again or a value is connected.

The setting applies per sender name. All graphs and actors receiving one name share one receiver
session, the first accepted receive decides its mode, and a call asking for the other mode is
refused and logged until the receiver is closed. To change it, set it before Play, or close the
receiver and receive again. A sender format other than BGRA8 or RGBA8, or a failure of the worker,
makes the session run synchronously; `GetSpoutStreamStatus` reports the requested mode, the
effective mode and why. While `r.Spout.GPUReceiver` is 0, a session that asked for Async Receive
uses the CPU readback path instead. Details: [Async Receive](BLUEPRINT_API.md#async-receive) and
[limitations](LIMITATIONS.md#async-receive-the-default).

## Colour space

The Color Space pin (advanced) decides how the received bytes are read. **Auto** decodes 8-bit
frames as sRGB, whether the sender publishes `_UNORM` or `_UNORM_SRGB`, and keeps 10-bit and
16-bit float frames linear. **Linear** applies no decoding. **sRGB** decodes sRGB-encoded values:
8-bit frames through the texture sampler, 10-bit frames by decoding each frame into a linear 16-bit
float texture (exact sRGB function, alpha unchanged, on the synchronous receive); it is refused for
16-bit float frames. See [ESpoutColorSpace](BLUEPRINT_API.md#espoutcolorspace).

**Receiving an Unreal viewport stream: use sRGB.** The GameViewport sender publishes the back
buffer's display (sRGB-encoded) values, in 10 bits by default. Spout carries no colour information,
so a 10-bit frame does not say whether it holds display values (a viewport) or linear values (a
10-bit render target), and Auto reads it as linear: right for the render target, too bright for the
viewport. With sRGB, the received texture is 16-bit float (`PF_FloatRGBA`), so an Optional Output
Render Target must be RGBA16f. HDR back buffers (PQ or scRGB) are not decoded by any setting.

An 8-bit `_UNORM` format does not say whether the bytes are sRGB-encoded or linear. This plugin's
own sender publishes `_UNORM` for both sRGB and Force Linear Gamma render targets, so the format
cannot tell the receiver which one it is. Auto follows the Spout convention that 8-bit bytes are
gamma-encoded, which is correct for an sRGB source. For a sender that publishes linear 8-bit data,
such as a Force Linear Gamma render target, set Color Space to Linear.

## Alpha (since 2.0)

The Alpha pin of both receive nodes (advanced) and the Spout Receiver actor's **Alpha** decide what happens to the
alpha of each received frame: **Use** (the default) keeps it, **Ignore** makes it 1 (opaque), for senders whose alpha
is not an opacity, and **Invert** makes it 1 - alpha, for a sender that publishes inverse opacity (a Scene Capture's,
for example). Ignore and Invert rewrite the alpha of each new frame in the received texture with one small GPU pass,
so the material and the Optional Output Render Target get it too; the colour is not touched. The Spout Receiver
actor's screen material (`M_SpoutDisplayUnlit`) is opaque, so alpha does not show on its screen: the picture looks the
same with every Alpha value.

Alpha belongs to the receiver session, like Color Space: the first accepted receive for a name decides it, and a call
asking for another one is refused as Alpha Conflict until Close Receiver. A Spout Receiver actor sharing a stream with
another consumer joins the settings in effect and says so in its Status. A sender can also fix alpha at the source
with its own Alpha option (see the [sender guide](SENDER.md#output-options-since-20)).

## Shared-texture access

Each copy takes Spout's cross-process access lock for the shared texture, so a frame is never read
while the sender is midway through writing it. If a peer (the sender or another receiver) holds the
texture, the copy waits at most `r.Spout.AccessWaitMs` (default 2 ms, clamped to 0 to 10) for it,
on the render thread, and goes ahead as soon as the peer lets go. If the texture is still busy
after that, the frame is not read yet: the receiver tries again on a later call and copies the
sender's newest frame then, so a frame the sender replaced in the meantime is lost, not queued. The
log says "shared-texture access was unavailable", at most once per stream every 5 seconds, and Get
Spout Stream Status counts each miss in `AccessMisses`. The wait applies to each copy attempt, not
to a whole frame, so several busy streams add up; Windows scheduling can make it last longer than
requested. `r.Spout.AccessWaitMs 0` restores zero-wait acquisition only; the plugin's other fixes
stay active. See [LIMITATIONS.md](LIMITATIONS.md#performance-and-diagnostics).

## Frame sampling

The receiver copies at most once per Unreal frame and each copy gets the sender's newest frame;
Spout does not queue frames. A frame the sender replaces before the next copy is never received,
even when access is never contended. When the sender and Unreal run at the same frame rate, their
timing drifts in and out of alignment, and near alignment single frames are skipped and the previous
frame is shown for one extra Unreal frame (in 60 fps testing, 87 to 89 % of frames in individual
10-second windows, about 99 % over whole runs). Running Unreal faster than the sender reduces this
but does not guarantee every frame. Keyed-mutex senders that hold their texture for long periods
can also cause runs of skipped frames. See [LIMITATIONS.md](LIMITATIONS.md#performance-and-diagnostics).

## Frame data and frame sync (since 2.0)

**Frame data.** [Get Spout Frame Data](BLUEPRINT_API.md#get-spout-frame-data) reads the text a sender publishes with
its frames: a sender in Unreal that uses Set Spout Frame Data, or an application built with the Spout SDK that writes
its memory buffer (`WriteMemoryBuffer`). Call it after the receive of the same frame. It returns `false` with an
empty text while the sender is not running or publishes no text; a sender that starts publishing text is found within
half a second. Reading the text does not need a receiver.

**Frame sync.** By default the asynchronous receive looks for a new frame every quarter of a millisecond. With
[Set Spout Receiver Wait For Sender Sync](BLUEPRINT_API.md#set-spout-receiver-wait-for-sender-sync) on, it waits for
the sender's frame sync signal instead and takes each frame as soon as the sender publishes it. The sender must signal frame sync (Signal Frame Sync in this plugin, `SetFrameSync` in
Spout SDK applications). Without signals the receiver still checks every 2 ms, so a sender that does not signal is
received, only less promptly. When several receivers wait for one sender, each signal wakes one of them and the
others take the frame at their next check. The synchronous receive does not wait for the signal.

## Materials

To drive a material from the received stream:

1. Create a material with a Texture Parameter (the example content has `M_SpoutMaterial`, lit, and
   `M_SpoutDisplayUnlit`, unlit; an unlit material shows the stream without the level's lights changing it).
2. Pass that material as Input Material to the Spout Receiver node.
3. Set Texture Parameter Name to match the parameter name inside the material. If you leave it
   empty the plugin uses `SpoutTexture` as the default name, so name your parameter
   `SpoutTexture` to match the default.
4. On the first call with a valid Input Material, the plugin creates a dynamic material
   instance, binds Out Texture to the parameter, and returns it as Out Mat.
5. Apply Out Mat to a mesh.

If you do not need a material, leave Input Material empty and use Out Texture directly, or use
the Optional Output Render Target.

## Render target output

If you pass an Optional Output Render Target, the received frame is copied into it on the same
render path as Out Texture. It is resized to the stream dimensions automatically. Two things
are not adjusted automatically and must match:

- The render target's **pixel format** must equal the received frame's format exactly. The plugin
  never reformats your asset at runtime.
- The render target must be **single-sampled** (no MSAA).

A target that fails either check is excluded from the copy and left completely untouched, and a
warning naming both formats is written to the log; the call still succeeds and Out Texture keeps
updating. If the target stays black while Out Texture works, check the log for that warning and
recreate the render target to match the sender. The recommended format is RGBA8 sRGB, which
matches the most common senders. See
[RENDER_TARGETS_AND_FORMATS.md](RENDER_TARGETS_AND_FORMATS.md).

Note: the `OutputRenderTarget` field on `FSenderStruct` is a separate, unused field and is not
the same as this parameter. The functional render-target output is the Optional Output Render
Target pin on the Spout Receiver node.

## Performance notes

- Prefer the default GPU-direct path. The legacy CPU readback path adds a full-frame copy,
  map, and upload each frame and becomes expensive at large resolutions or high frame rates.
- Use a timer instead of Tick when you do not need full frame-rate updates.
- Out Texture is recreated only when the stream size changes, so steady-state receiving reuses
  the same texture.
