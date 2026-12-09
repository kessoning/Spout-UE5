# Media Framework (since 2.0)

SpoutPlugin also works through Unreal's Media Framework, in two assets:

- A **Spout Media Source** plays a Spout sender in a Media Player. The picture then reaches anything that uses a Media
  Texture: materials, meshes, UMG widgets.
- A **Spout Media Output** publishes a viewport or a render target as a Spout sender through Media Capture.

Both use the same receiver and sender as the rest of the plugin, with the same names, formats, colour handling, limits
and sender list. They suit projects already built around Media Players and Media Capture. When all you need is a
texture in a material or a render target, the Spout Receiver actor and the receive nodes do less work per frame (see
[Performance](#performance)).

Both assets are Windows only, like the rest of the plugin. The plugin enables the engine's Media IO Framework plugin,
which Media Capture needs.

## Spout Media Source

### Setup

1. In the Content Browser, choose **Add** (or right-click) > **Media** > **Spout Media Source**.
2. Open the asset and set **Sender Name** to the name of the sender to play. The **List Spout Senders** node and the
   Spout Receiver actor's sender list show the names that are running.
3. Create a **Media Player** (**Add** > **Media** > **Media Player**). In the dialog that follows, tick **Video output
   Media Texture asset** to create its Media Texture.
4. Open the source in the player. In Blueprint, call **Open Source** on the Media Player with the Spout Media Source.
   With **Play on Open** (on by default) it plays at once.
5. Use the Media Texture wherever a texture is expected, for example in a material's Texture Sample.

### Settings

| Setting | Default | What it does |
|---|---|---|
| Sender Name | none | The sender to play. It follows the same name rules as the receive nodes; a source without a name is not valid. |
| Color Space | Auto | How 8-bit frames are read, as on the receive nodes: Auto, sRGB or Linear. See [Colour space](RECEIVER.md#colour-space). 10-bit and floating-point frames are always linear. |
| Alpha | Use | Use, Ignore or Invert, as on the receive nodes. See [Alpha](RECEIVER.md#alpha-since-20). |
| Async Receive (advanced) | on | As on the receive nodes. See [Async Receive](RECEIVER.md#async-receive). |

### Playback

- A Spout sender is a live stream. The player has no duration, no seeking and no audio. Play and Pause are the
  only controls; Pause keeps the current frame.
- On every engine frame the player takes the newest frame the sender has published.
- When the sender is not running, or stops, the Media Texture keeps the last frame it showed (nothing at first),
  and the player keeps looking for it. Frames resume as soon as a sender of that name runs again. The reason is
  written once to the log, under `LogSpoutMedia`.
- When the sender changes size, the Media Texture follows.
- The Media Player's **Time Delay** has no effect: each frame is shown as soon as it arrives.
- **Close** on the Media Player stops receiving.

### Opening a sender by URL

A Media Player can also play a sender without a Spout Media Source asset: call **Open Url** with `spout://`
followed by the sender name exactly as the sender spells it, for example `spout://TouchDesigner`. The name is not
percent-encoded. A player opened this way uses the default settings (Color Space Auto, Alpha Use, Async Receive
on); use a Spout Media Source for anything else.

### Sharing a sender with other receivers

Media Players, Spout Receiver actors and receive nodes can all show the same sender at once; they share one receiver
for that name. The first one to receive fixes the colour space and alpha settings until that receiver closes. A Spout
Media Source whose settings differ shows nothing and writes the reason to the log. Give every user of one sender the
same Color Space and Alpha.

## Spout Media Output

### Setup

1. In the Content Browser, choose **Add** > **Media** > **Spout Media Output**.
2. Open the asset and set **Sender Name**. When it is empty, the sender takes the asset's name.
3. Optionally change **Output Options**. They are the options of the Spout Sender With Options node; see
   [Output options](SENDER.md#output-options-since-20). A new Spout Media Output starts with Alpha **Auto**, so a
   captured viewport is published opaque and a render target with its own alpha.
4. In Blueprint, call **Create Media Capture** on the Spout Media Output and keep the result in a variable. Then call
   **Capture Active Scene Viewport** or **Capture Texture Render Target 2D** on it.
5. **Stop Capture** stops publishing and closes the sender.

### What is published

- The whole viewport or render target, at its own size. Media Capture refuses to start a **Custom** crop that begins
  away from the top-left corner; the other crop modes select the whole source. Use **Output Size** in the output
  options to publish a different size.
- The source's format is kept when Spout can share it: 8-bit RGBA or BGRA, 10-bit RGB10A2 or 16-bit float RGBA. Other
  formats are converted, 8-bit ones to BGRA8 and wider ones to RGBA16F. **Publish As** in the output options chooses
  the format instead.
- One frame per engine frame, at the end of the frame, unless **Max Frame Rate** in the output options is lower.
- The capture's **Capture Phase** decides how the output options read the captured image. **End Frame** (the
  default) captures the viewport or render target as described above. **Before Post Processing** and **After Motion
  Blur** capture the scene's colour before tone mapping: linear values, published as they are unless the output
  options convert them, and with Alpha **Auto** published opaque. **After Tone Map** and **After FXAA** hold display
  values, as a viewport does.
- When **Auto Restart On Source Size Change** restarts the capture because the viewport or render target changed
  size, the sender stays open and changes size with it, so receivers keep the stream.

The output asks Media Capture for the project's back-buffer format, so every viewport is accepted. When a render
target's format differs from it, Media Capture writes this warning once:

```
The Render Target pixel format doesn't match with the requested pixel format. Render target will be automatically converted. This could have a slight performance impact.
```

With a Spout Media Output, Media Capture converts nothing: the plugin receives the render target in its own format
and handles it as described above. The warning can be ignored.

## Performance

- **Spout Media Source.** Each new frame is received as on the receive nodes. It is then copied on the graphics card
  into a frame the Media Player owns, and the Media Texture draws that frame into its own texture. That is two
  passes at the frame's size more than the Spout Receiver actor needs, which is why the receiver actor and the receive
  nodes are the lighter choice when a material or a render target is all you need.
- **Spout Media Output.** Media Capture hands the plugin the viewport or render target itself. The plugin copies it
  into the shared texture on the graphics card, as the send nodes do. Nothing is read back to the CPU, and the game
  does not wait for the graphics card.

## C++

The assets are in the `SpoutMedia` module. Add it to your module's dependencies to use `USpoutMediaSource`
(`SpoutMediaSource.h`) and `USpoutMediaOutput` (`SpoutMediaOutput.h`) from C++.
