# Sender Workflow

The sender publishes a UE texture to other Spout applications as a shared GPU texture. There
are three sources, selected by the `Send Texture From` pin on the Spout Sender node. The pin defaults to
Game Viewport Only. A fourth value, Camera, is a source of the Spout Sender actor (see
[Camera sender](#camera-sender-since-20)); the node refuses it.

**Upgrading from a version where Game Viewport was the default:** when an existing node is reconstructed (for
example when its Blueprint is loaded in the editor), Unreal compares the pin's saved value with its default; it
does not track whether you selected that value yourself. An unconnected pin set to Game Viewport therefore
switches to Game Viewport Only, even if you selected Game Viewport explicitly. Texture Render Target 2D selections
and connected inputs remain intact. To retain whole-window capture, select Game Viewport (Whole Window) after
upgrading and save the Blueprint.

## Without a Blueprint: the Spout Sender actor

Drag **Spout Sender** from the Place Actors panel (category Spout) into the level and press Play. It sends Game
Viewport Only by default; its Details panel has the same settings as the Spout Sender node. See the README section
"Drag-and-drop actors" and [BLUEPRINT_API.md](BLUEPRINT_API.md#placeable-actors-spout-sender-and-spout-receiver).

**Sending while you edit the level (since 1.1.0).** Set Edit > Project Settings > Plugins > Spout > Startup Policy to
Editor and Play and turn on the actor's **Send In Editor**. In the editor, Game Viewport Only sends the level editor's
active viewport, Game Viewport (Whole Window) the level editor's window, and a Texture Render Target is sent as during
Play. When you press Play, Play's copy of the actor takes the name over; the editor's sender continues when Play
ends. Unreal updates the level only while a level viewport is Realtime: without one the stream pauses, and the
actor's Status and the Output Log say so (Ctrl+R in the viewport resumes it). The stream also pauses while Unreal is
in the background with Editor Preferences > General > Performance > Use Less CPU when in Background on (Unreal's
default); the Status then names that setting, and turning it off keeps the stream running. The Spout Sender node
itself still sends only while the game runs.

**Pausing (since 2.0).** The actor's **Paused** keeps the name published but sends no new frames, so receivers keep
showing the last one and do not lose the stream. **Enabled** off, by contrast, closes the stream.

## Output options (since 2.0)

The Spout Sender actor's **Output** section, the Spout Camera Sender component's, and the **Spout Sender With
Options** node (an Options input of type Spout Send Options) change how frames are published. With every option at
its default the source is published as it is, exactly as the Spout Sender node does, and nothing extra runs. Any other
value adds one GPU pass per published frame for that name, which writes a copy of the frame with the options applied
and publishes that copy.

| Option | Values | What it does |
|---|---|---|
| Alpha | Unchanged, Opaque, Invert, Premultiply, Auto | Opaque sends alpha 1: a standard Unreal scene writes alpha 0 into the viewport, which many receivers show as transparent or empty. Invert sends 1 - alpha: a Scene Capture 2D writes inverse opacity. Premultiply multiplies colour by alpha. Auto is opaque for viewport and camera sources and unchanged for render targets. |
| Publish As | Same As Source, 8-bit (most compatible), 16-bit Float | 8-bit publishes BGRA8, the format every receiver accepts (some, such as the OBS Spout2 plugin, are reported to accept 8-bit only). 16-bit Float publishes RGBA16F. |
| Color | Auto, sRGB (match the viewport), Linear | The values published. Auto follows the format: 8-bit carries sRGB display values, 16-bit float linear values, Same As Source sends them unchanged. sRGB sends what the Unreal viewport shows, Linear sends linear values. |
| Output Size | Same As Source, Percentage, Fixed Size | Scales the published frame. A reduction is filtered (several samples per pixel), so it does not shimmer. A fixed size stretches the picture when the aspect ratios differ. |
| Flip Vertically | on or off | Publishes the picture upside down, for receivers that expect the first row at the bottom. |
| Max Frame Rate | frames per second, 0 for every frame | Publishes at most that many frames per second. Frames in between are skipped (a skipped frame still returns true): receivers keep the last one, and the copy, or for a camera the scene render, is saved. |

**Display and linear values.** Which values a source holds follows the plugin's convention: viewports and 8-bit
render targets with their sRGB flag (Force Linear Gamma off) hold sRGB display values; 8-bit render targets with Force
Linear Gamma, 10-bit and 16-bit float render targets hold linear values. The Color option converts between the two
with the exact sRGB curve, so a 16-bit float Final Color (HDR) render target published as 8-bit shows in a receiver
as it does in Unreal, instead of too dark. An 8-bit sRGB render target is read through its sRGB view, which the
graphics card decodes; publishing it as display values again gives back every byte exactly.

**Newly placed actors.** A Spout Sender placed or spawned since 2.0 starts with Alpha Auto, so a viewport stream is
opaque, unless its Blueprint class or spawn template sets another Alpha. Spout Senders saved with an earlier version keep
Unchanged, and the Spout Sender node is unchanged. Reset to Default on Alpha sets Unchanged, the class default.

**Viewport sources.** The pass reads a copy of the viewport (Game Viewport Only already makes one; Game Viewport
(Whole Window) makes one only for names with options), so options on a viewport source cost one copy and one pass. A
Game Viewport (Whole Window) name whose options start or stop changing its frames is published again, so a receiver
sees it restart once.

## Camera sender (since 2.0)

Two ways to send a camera's view, rendered for the stream by a Scene Capture that follows the camera:

- **Spout Sender actor, Send From Camera:** pick the camera (usually a Cine Camera Actor) in the actor's **Camera**
  section and set **Camera Resolution**.
- **Spout Camera Sender component:** add it to a camera actor or to any actor or Blueprint with a camera component
  (Add > Spout Camera Sender). It sends that camera by itself, with no Spout Sender actor; its **Camera** property can
  point at another camera. It has the actor's Enabled, Spout Name, Paused, Send In Editor and Output settings.

The capture follows the camera every frame: location, rotation, field of view (a Cine Camera's filmback and focal
length), orthographic width and post-process settings (focus and depth of field included). With **Match Camera Aspect
Ratio** on (the default) the height is the width divided by the camera's aspect ratio, so nothing is cropped or
stretched. **Show Only** and **Hidden** actor lists choose what is rendered (the component also has every Scene
Capture setting).

The camera is rendered as Final Color (with tone curve), linear 16-bit float, and published by default (Publish As
Same As Source) as 8-bit display values with Alpha Auto (opaque): what a viewport would show, in the format every
receiver accepts. Publish As 16-bit Float sends the linear values instead.

**Cost:** a camera sender renders the scene once more, at its own resolution; Game Viewport Only does not. Use Max
Frame Rate to render less often: a skipped frame is not rendered at all.

**Publish Camera Data** (off by default, on both) sends, with each frame, the view that frame was rendered with: the
frame number, the world time, the timecode when the engine has one, the camera's location and rotation, its field of
view or orthographic width, and the frame's size. A receiving game reads it with
[Get Spout Camera Data](BLUEPRINT_API.md#get-spout-camera-data), for example to place a matching camera for a
projection or an overlay. It travels as the sender's [frame data](#frame-data-and-frame-sync-since-20), one line of
JSON, so other Spout applications can read it too:

```json
{"type":"spout-camera","version":1,"frame":1250,"time":20.82,"timecode":"00:00:20:24","timecodeRate":[30,1],
 "location":[120,-340,560],"rotation":[-15,30,0],"fov":40,"projection":"perspective","orthoWidth":512,
 "width":1920,"height":1080}
```

The values are in Unreal's units and axes: centimetres, Z up, rotation as pitch, yaw and roll in degrees, and `fov`
the horizontal field of view in degrees. `timecode` and `timecodeRate` appear only when the engine has a timecode.
Readers should ignore keys they do not know; a later version may add some. While Publish Camera Data is on, it
replaces any text set with Set Spout Frame Data for that name; turning it off clears the frame data.

## Frame data and frame sync (since 2.0)

A sender can publish a short text with its frames, and can signal each frame it publishes. Both use the mechanisms
of the Spout SDK, so they work with other Spout applications as well as with receivers in Unreal.

**Frame data.** Call [Set Spout Frame Data](BLUEPRINT_API.md#set-spout-frame-data) before the Spout Sender call of a
frame: a frame number, a timecode, a cue name or camera values as JSON. Every later frame of the name carries the same
text until you set it again; an empty text clears it. Receivers read it with
[Get Spout Frame Data](BLUEPRINT_API.md#get-spout-frame-data), and applications built with the Spout SDK with
`ReadMemoryBuffer`. The text is limited to the buffer size chosen on the first call (4096 bytes of UTF-8 by default,
up to 1 MB); a longer text is refused with a warning and the previous one stays. The text is written only when it
changes, so an unchanged text costs nothing per frame.

**Frame sync.** Turn on **Signal Frame Sync** in the sender's options (the Spout Sender actor's Output section, or
Make Spout Send Options on the Spout Sender With Options node). After each frame is published the sender signals the
Spout SDK's frame sync event for its name, and a receiver that waits for it takes the frame at once instead of
finding it at its next check. In Unreal that is a receiver with
[Set Spout Receiver Wait For Sender Sync](BLUEPRINT_API.md#set-spout-receiver-wait-for-sender-sync); in other
applications, `WaitFrameSync`. The signal adds no GPU work. Off by default.

Both apply to render-target, camera and viewport senders. Closing the sender removes its text and its sync event.

## Sources

### GameViewport (shown as "Game Viewport (Whole Window)")

Sends the active game viewport backbuffer: the whole window that shows the game viewport. In a
packaged or standalone game that is the game; in Play In Editor it is the whole editor window, with its toolbars and
panels. Use Game Viewport Only to send just the game while playing in the editor. Internally the plugin hooks the Slate renderer's
"back buffer ready to present" event and queues the capture there, so the copy happens at the
correct point in the frame. Because of this:

- The game window must be actively rendering. A minimized window does not present a backbuffer.
- The backbuffer is captured in its Present state and transitioned for the copy, then restored.

When using GameViewport, leave the Texture Render Target 2D pin empty.

### GameViewportOnly (shown as "Game Viewport Only")

Sends only the rendered game viewport. It uses the same back-buffer event as GameViewport, then copies the game
viewport's rectangle out of the back buffer on the GPU into a texture the plugin owns and publishes that.

- **Included:** everything drawn inside the game viewport: the 3D scene, the HUD (Canvas drawing) and UMG widgets
  added to the viewport or to a player's screen.
- **Editor overlays inside the viewport:** in Play In Editor, the editor draws a few things over the viewport's own
  area, and those are part of the stream because they are inside the rectangle. Measured on UE 5.8: the 1-pixel
  blue focus line along the top edge, shown while the level viewport is the active one. From the engine source,
  not captured in validation: a green border that fades out about 1.5 s after Play starts, and a red-tinted border
  while paused at a Blueprint breakpoint. A packaged or standalone game has none of these.
- **Left out:** everything outside the game viewport's rectangle: in Play In Editor the editor's toolbars, panels,
  tabs and borders; in a packaged game, any part of the window the viewport does not cover.
- **Size:** the viewport's size on screen in physical pixels (display scaling included). Resizing the window or
  the editor layout changes the stream's size, as a resize does for GameViewport.
- **Colour:** the same format and values as GameViewport (display values; a receiving Unreal should use Color
  Space sRGB on a 10-bit back buffer).
- **Only while playing:** outside Play there is no game viewport, so nothing is sent and the Spout Sender node
  returns false. To send the editor's level viewport outside Play, use a Spout Sender actor with Send In Editor
  (above).
- **Resizing:** a new size is logged once it has held for half a second, so dragging a window edge gives one line.

Leave the Texture Render Target 2D pin empty, as for GameViewport.

### TextureRenderTarget2D

Sends the contents of a `UTextureRenderTarget2D` you provide. The render target's RHI texture
is resolved on the game thread and the GPU copy is enqueued on the render thread. A common way
to fill the render target is with a `SceneCapture2D` - see [SCENECAPTURE2D.md](SCENECAPTURE2D.md).

## Stream name rules

- The Spout Name uniquely identifies the stream and must match the receiver's name exactly,
  including case.
- Only one sender can own a given name at a time. Two senders sharing a name conflict.
- The registry is keyed by name and type, so a sender and a receiver may use the same name in
  the same process without corrupting each other.

## Lifetime and update behavior

- The sender must be called continuously (Tick or timer) to request continuous frame updates; registration persists until close.
  There is no background thread keeping it running between calls.
- The shared texture is created or resized automatically when the source dimensions or format
  change. On the first valid send the stream is registered in Spout's global registry; later
  sends update it.
- Call Close Sender to remove a sender and release its shared handle. Close is scoped to the
  sender entry only and leaves any receiver with the same name untouched.

## How the copy works

The plugin runs UE on the DirectX 12 RHI but Spout shares DirectX 11 textures. By default (the
shared-slot path) Unreal copies the source texture into a plugin-owned "slot" texture with an
ordinary RHI copy and the render thread waits at most 1 s for that copy; the plugin's native
DirectX 11 device, on the same adapter, then copies the slot into the Spout-owned shared DX11
texture under the stream's access lock. No Unreal texture is wrapped for DirectX 11; see
[Limitations](LIMITATIONS.md#interop-path). No CPU readback and no disk or network transfer are
involved on the send path.

## Performance notes

- Cost scales with resolution. Larger textures cost more GPU copy time and bandwidth per frame.
- Use a timer instead of Tick when you do not need full frame-rate updates.
- The shared texture and the slot are cached and reused while geometry and format are stable, so steady-state
  sending avoids reallocations.
- Keep per-frame Blueprint logic around the send call minimal.

## Known constraints

- Without output options, no colour conversion is applied: the pixel bytes and alpha are shared
  unchanged (see [Output options](#output-options-since-20) for alpha, format and colour).
  Every 8-bit source is published as the plain `_UNORM` format (`B8G8R8A8_UNORM` or
  `R8G8B8A8_UNORM`), never `_UNORM_SRGB`, because Spout 2.007's OpenGL receivers, including the
  Spout Demo Receiver 2.007.015, refuse `B8G8R8A8_UNORM_SRGB`.
- Keeping the bytes unchanged does not keep the sRGB format tag: an sRGB render target (Force
  Linear Gamma off) and a Force Linear Gamma render target both publish `_UNORM`, so a receiving
  application cannot tell the source's colour intent from the format. `_UNORM` does not mean the
  bytes are linear. By the Spout convention 8-bit `_UNORM` bytes are gamma-encoded (sRGB), which
  is what an sRGB render target produces and what receivers on Auto expect; a Force Linear Gamma
  target stores linear values, so set its receiver's Color Space to Linear. Manage colour on the
  source side (Capture Source, render target format and gamma) and pair it with the receiver's
  Color Space pin.
- The GameViewport source sends the back buffer as it is: the values Unreal shows on screen,
  encoded for an sRGB display, in `R10G10B10A2_UNORM` by default, with the alpha Unreal wrote (0
  in a standard scene). Applications that show the values as they are (the Spout Demo Receiver,
  for example) show it as Unreal did. A receiving Unreal must set Color Space to sRGB: on Auto it
  reads 10-bit values as linear and the image looks too bright. A back buffer with HDR output
  enabled holds an encoding that no receiver setting decodes.
- Each publish takes Spout's cross-process access lock for the shared texture. If a receiver holds
  the texture, the publish waits at most `r.Spout.AccessWaitMs` (default 2 ms, clamped to 0 to 10)
  on the render thread for it to finish. If it is still busy after that, the frame is skipped
  rather than overwritten mid-read, and the next frame is published once the texture is free. The
  skip is logged as "shared-texture access was unavailable", at most once per stream every 5
  seconds, and counted in Get Spout Stream Status (`AccessMisses`). The wait applies to each
  publish, not to a whole frame; see [LIMITATIONS.md](LIMITATIONS.md#performance-and-diagnostics).
- Windows-only, DirectX 12 RHI required.

See the [Blueprint API Reference](BLUEPRINT_API.md) for the exact Spout Sender and Close Sender
signatures.
