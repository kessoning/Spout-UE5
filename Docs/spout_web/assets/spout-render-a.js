// Copyright (c) 2025-2026 Giovanni Muzio (Kesson)
// SPDX-License-Identifier: MIT
// Spout plugin for Unreal Engine 5 - https://github.com/kessoning/Spout-UE5

/* SpoutPlugin Docs — render part A: hero -> materials (sections 01-14) */
window.RENDER_A = function () {
  const out = [];

  /* ===================== HERO ===================== */
  out.push(`
  <section class="section" id="hero" data-screen-label="hero" style="padding-top:48px">
    <div class="hero">
      <div class="hero-copy reveal">
        <div class="hero-tag mono">${ICON.pulse(14)} GPU TEXTURE SHARING / UNREAL ENGINE 5</div>
        <h1 class="hero-title">Spout<span class="hl">Plugin</span></h1>
        <p class="hero-sub">Unreal Engine 5 Spout Sender / Receiver Plugin</p>
        <p class="hero-lead">Share live GPU textures between Unreal Engine and real-time applications such as TouchDesigner, Resolume, Notch and OBS. Drag-and-drop actors, Blueprint nodes or C++; the transfer stays on the GPU.</p>
        <div class="hero-btns">
          <a class="btn primary" href="#qs-actors">${ICON.bolt(16)} Quick Start</a>
          <a class="btn" href="#api">${ICON.terminal(16)} Blueprint API</a>
          <a class="btn" href="#troubleshooting">${ICON.wrench(16)} Troubleshooting</a>
          <a class="btn ghost" href="#install">${ICON.download(16)} Download <span class="mono tiny">(GitHub)</span></a>
        </div>
        <div class="hero-pills">
          <span class="pill"><span class="dot"></span>v${C.esc(SPOUT.facts.version)}</span>
          <span class="pill"><span class="dot"></span>${C.esc(SPOUT.facts.engine)}</span>
          <span class="pill warn"><span class="dot"></span>Windows only</span>
          <span class="pill warn"><span class="dot"></span>DX12 required</span>
          <span class="pill"><span class="dot"></span>No code needed</span>
        </div>
      </div>
      <div class="hero-diagram reveal" aria-hidden="true">
        <div class="hd-label mono">LIVE TEXTURE STREAM</div>
        ${heroBridge()}
      </div>
    </div>
  </section>`);

  /* ===================== 1. WHAT IT IS ===================== */
  out.push(C.section("what", `
    ${C.secHead("01", "Overview", "What SpoutPlugin Is",
      "Spout is a Windows technology for sharing GPU textures between real-time applications with no disk or network transfer. One application publishes a texture - a <strong>sender</strong> - and another reads it live - a <strong>receiver</strong>. It is widely used to move video between tools such as TouchDesigner, Resolume, Notch and OBS.")}
    <div class="reveal">
      <p class="sec-intro" style="margin-bottom:22px">SpoutPlugin brings Spout into Unreal Engine 5. It sends Unreal's rendered output, a camera's view or any render target to other Spout applications, and receives Spout streams back into Unreal as textures, materials and render targets. <strong>The transfer stays on the GPU</strong>; the optional CPU receive path, for debugging, reads back through system memory.</p>
    </div>

    <div class="reveal" style="margin:24px 0">
      <div class="toggle-row" role="tablist" id="sr-toggle">
        <button class="active" data-sr="send" role="tab">${ICON.send(14)} Sender</button>
        <button data-sr="receive" role="tab">${ICON.receive(14)} Receiver</button>
      </div>
      <div id="sr-flow">${C.flow([
        { label: "Source", name: "Unreal Engine", sub: "viewport, camera or render target" },
        { label: "Bridge", name: "D3D12 to D3D11", sub: "shared texture, on the GPU" },
        { label: "Out", name: "TouchDesigner", sub: "or any Spout app" }
      ])}</div>
      <p class="hint-line mono">Sender: Unreal &rarr; external app</p>
    </div>

    <h3 class="block-title reveal">Three ways to use it</h3>
    <div class="grid grid-2 reveal">
      <div class="panel"><h3 class="block-title" style="margin-top:0">${ICON.box(16)} Drag-and-drop actors</h3><p style="font-size:14.5px;margin:0">Place a <strong>Spout Sender</strong> or a <strong>Spout Receiver</strong> from the Place Actors panel (category Spout) and press Play. The receiver shows the stream on its own unlit screen. With Send In Editor or Receive In Editor they also stream while the level is edited. A <strong>Spout Camera Sender</strong> component, added to a camera, sends that camera's view by itself.</p></div>
      <div class="panel"><h3 class="block-title" style="margin-top:0">${ICON.terminal(16)} Blueprint nodes and C++</h3><p style="font-size:14.5px;margin:0">Spout Sender, Spout Sender With Options, Spout Receiver With Material, Close Sender, Close Receiver and the other nodes in the Spout category, for full control from any Blueprint. The same functions and actors are available from C++.</p></div>
    </div>

    <h3 class="block-title reveal">The problem it solves</h3>
    <div class="reveal">${C.callout("tip", "Why a bridge exists",
      "Spout shares <strong>DirectX 11</strong> textures, while Unreal Engine 5 runs on the <strong>DirectX 12</strong> RHI. The plugin bridges Unreal's D3D12 textures to Spout's D3D11 shared textures on the GPU: by default Unreal copies into a plugin-owned slot texture and a native DirectX 11 device on the same graphics card copies the slot into Spout's texture. You never touch this directly - it is why DirectX 12 is required and why the plugin is Windows-only.", ICON.layers(20))}</div>

    <div class="grid grid-2 reveal" style="margin-top:24px">
      <div class="panel">
        <h3 class="block-title" style="margin-top:0;color:var(--success)">${ICON.check(16)} What it does</h3>
        <p style="font-size:14.5px;margin:0">Sends the game view (with or without the editor around it), a camera or a render target, and receives into a texture, a material, a render target or the receiver actor's own screen. Output options set alpha, 8-bit or 16-bit float, sRGB or linear values, size, vertical flip and a frame-rate cap.</p>
      </div>
      <div class="panel">
        <h3 class="block-title" style="margin-top:0;color:var(--warn)">${ICON.x ? ICON.x(16) : ""} What it does not do</h3>
        <p style="font-size:14.5px;margin:0">It is not a video codec, not a network streaming solution and not a colour-management system. It applies no gamma or colour change when sending, unless an output option asks for the sRGB encode or decode. Windows only, DirectX 12 required.</p>
      </div>
    </div>

    <h3 class="block-title reveal">Typical use cases</h3>
    <div class="reveal">${C.leadList([
      "Send an Unreal scene or a Cine Camera's view into TouchDesigner for compositing, projection mapping or LED output.",
      "Receive a live feed from another tool into Unreal and show it on a screen in the level, or use it in a material.",
      "Build a real-time pipeline between Unreal and a media server or VJ setup, including while the level is being edited."
    ])}</div>
  `));

  /* ===================== 2. REQUIREMENTS ===================== */
  const reqs = [
    ["Windows 64-bit", "The only supported platform.", "must"],
    ["Unreal Engine " + SPOUT.facts.engine.replace("UE ", ""), "Each prebuilt archive matches exactly one engine version.", "must"],
    ["DirectX 12 RHI enabled", "The plugin will not initialize on any other RHI. It logs \"SpoutPlugin requires DX12 RHI; interop disabled for this session.\" and stops.", "must"],
    ["Spout.dll", "Bundled under Source/ThirdParty/Spout/lib/amd64/ and staged to the plugin's Binaries/Win64/ at build time.", "must"],
    ["Media IO Framework", "An engine plugin that Unreal enables together with this one (it also enables OpenColorIO). It provides the Media Capture behind the Spout Media Output. Ships with the engine; leave it on.", "must"],
    ["Same GPU on both ends", "Spout's shared textures do not span GPUs. A sender on another graphics card is refused, and the log names both GPUs.", "must"],
    ["Visual Studio 2022", "With the C++ workload, its MSVC toolchain and a Windows SDK supported by your engine version - for source builds and for packaging a game. Not needed to open a project with the prebuilt plugin in a matching editor.", "maybe"]
  ];
  out.push(C.section("requirements", `
    ${C.secHead("02", "Setup", "Requirements",
      "Everything you need before the first stream runs. The two hard gates are <strong>Windows</strong> and <strong>DirectX 12</strong> - the plugin refuses to initialize without them.")}
    <div class="panel reveal" style="padding:6px 0">
      ${reqs.map(r => `
        <div class="req-row">
          <div class="req-status ${r[2] === "must" ? "req" : "opt"}">${r[2] === "must" ? ICON.check(13) : ICON.info(13)}</div>
          <div class="req-main"><b>${r[0]}</b><div class="req-sub">${r[1]}</div></div>
          <span class="req-tag ${r[2]}">${r[2] === "must" ? "required" : "source build"}</span>
        </div>`).join("")}
    </div>
    <details class="xnote reveal">
      <summary>${ICON.layers(17)} Why DX12? <span class="xchev">${ICON.chevron(16)}</span></summary>
      <div class="xbody">Spout shares DirectX 11 textures, while Unreal Engine 5 runs with the DirectX 12 RHI. The plugin bridges Unreal's D3D12 textures to Spout's D3D11 shared textures on the GPU. You never interact with the bridge directly - it is exactly why the plugin is DX12-only and Windows-only.</div>
    </details>
  `));

  /* ===================== 3. INSTALLATION ===================== */
  out.push(C.section("install", `
    ${C.secHead("03", "Setup", "Installation & Project Setup",
      "Get the plugin into your project, switch the project to DirectX 12, confirm the plugin is enabled, then check the Output Log.")}
    <div class="tabs reveal" id="install-tabs">
      <div class="tab-bar" role="tablist">
        <button class="tab-btn active" data-tab="t0" role="tab"><span class="tnum">01</span>Precompiled Binary</button>
        <button class="tab-btn" data-tab="t1" role="tab"><span class="tnum">02</span>Source Build</button>
        <button class="tab-btn" data-tab="t2" role="tab"><span class="tnum">03</span>Set DirectX 12</button>
        <button class="tab-btn" data-tab="t3" role="tab"><span class="tnum">04</span>Enable Plugin</button>
        <button class="tab-btn" data-tab="t4" role="tab"><span class="tnum">05</span>Verify Loaded</button>
      </div>

      <div class="tab-panel active" id="t0">
        ${C.steps([
          { t: "Download the ZIP that matches your <b>exact</b> engine version.", note: "Free precompiled ZIPs, one per engine version, are on the project's <a href='https://github.com/kessoning/Spout-UE5/releases/tag/v2.0.0'>GitHub Releases page</a>. The plugin is also free on <a href='https://www.fab.com/listings/ff45ced8-4700-4b23-8683-6bf187c05a56'>Fab</a>, which installs it into the engine. Patreon is optional support, never required for a download." },
          { t: "Extract the SpoutPlugin folder into your project's <code>Plugins/</code> folder, for example <code>MyProject/Plugins/SpoutPlugin/</code>." },
          { t: "Confirm <code>Spout.dll</code> is at <code>Plugins/SpoutPlugin/Binaries/Win64/Spout.dll</code>, beside <code>UnrealEditor-SpoutPlugin.dll</code>." },
          { t: "Set the project RHI to DirectX 12 (tab 03)." },
          { t: "Open the project. If Unreal offers to rebuild the plugin because it was compiled for another engine version, use the matching ZIP or build from source." }
        ])}
        ${C.figure("SP-003")}
      </div>

      <div class="tab-panel" id="t1">
        ${C.steps([
          { t: "Use a C++ project, the supported source-build workflow (for a Blueprint-only project, add a C++ class first: Tools &gt; New C++ Class). Copy SpoutPlugin into <code>MyProject/Plugins/</code>." },
          { t: "Set the project RHI to DirectX 12." },
          { t: "Right-click the <code>.uproject</code> and choose Generate Visual Studio project files." },
          { t: "Build from Visual Studio, or let the editor compile when it prompts." }
        ])}
        ${C.callout("tip", "Automatic staging", "Spout.dll is staged automatically: the plugin registers it as a runtime dependency, which places it in the plugin's <code>Binaries/Win64</code> for a source build, and next to the game executable in a packaged game. <strong>Do not copy it by hand.</strong>")}
        ${C.figure("SP-004")}
      </div>

      <div class="tab-panel" id="t2">
        ${C.callout("info", "Project Settings path", "<code>Edit &gt; Project Settings &gt; Platforms &gt; Windows &gt; Default RHI &gt; DirectX 12</code>, then restart the editor when prompted.")}
        ${C.figure("SP-002")}
      </div>

      <div class="tab-panel" id="t3">
        <p>A plugin in the project's <code>Plugins/</code> folder is enabled by default. A copy installed into the engine (for example by Fab) may need enabling in each project. To confirm: <code>Edit &gt; Plugins</code>, search "Spout Plugin" and check that it is enabled. Restart the editor if you change the state.</p>
        ${C.figure("SP-001")}
      </div>

      <div class="tab-panel" id="t4">
        <p>Open the Output Log (<code>Window &gt; Output Log</code>, or <code>Saved/Logs/&lt;Project&gt;.log</code>) and look for <code>Spout Plugin Loaded</code> from <code>LogSpoutPlugin</code>. On first use you should also see <code>Spout interop initialized: shared-slot path.</code></p>
        ${C.callout("warn", "If Spout.dll is missing", "The plugin logs an explicit startup error or warning naming the paths it checked. See Troubleshooting for the recovery steps.")}
        ${C.figure("SP-013")}
      </div>
    </div>
  `));

  /* ===================== QUICK START (04-07) ===================== */
  out.push(C.section("quickstart", `
    ${C.secHead("04 - 07", "Quick Start", "Four ways in",
      "Pick a starting point. The first needs no Blueprint at all; the other three build the same streams with Blueprint nodes. Each card expands into the full steps, its screenshot placeholders and the mistake people hit most.")}
    <div class="grid reveal" id="qs-cards" style="gap:14px"></div>
  `));

  /* The quick-start cards are injected by app.js into #qs-cards (so each gets its own id/anchor) */

  /* ===================== 8. SENDER WORKFLOW ===================== */
  out.push(C.section("sender", `
    ${C.secHead("08", "Workflow", "Sender Workflow",
      "The sender publishes an Unreal texture to other Spout applications as a shared GPU texture. Use the <strong>Spout Sender</strong> actor, with no Blueprint, or the <strong>Spout Sender</strong> node. The source is the actor's <strong>Send From</strong> or the node's <strong>Send Texture From</strong>.")}
    <div class="reveal" style="margin:6px 0 22px">
      <div class="toggle-row" id="sender-toggle">
        <button class="active" data-mode="vpo">${ICON.monitor(14)} Game Viewport Only</button>
        <button data-mode="vp">${ICON.grid(14)} Whole Window</button>
        <button data-mode="rt">${ICON.target(14)} Render Target</button>
        <button data-mode="cam">${ICON.image(14)} Camera</button>
      </div>
      <div id="sender-mode">
        <div class="panel" data-mode-panel="vpo">
          <p style="margin-top:0"><strong>The default.</strong> Sends only the rendered game viewport: the 3D scene, the HUD and UMG widgets on it, without the editor's toolbars and panels in Play In Editor. Its size follows the viewport on screen, in physical pixels. It sends only while the game is running (the node returns false outside Play); a Spout Sender actor with Send In Editor sends the level editor's active viewport instead. In Play In Editor a few editor overlays drawn inside the viewport are included, such as the 1-pixel blue focus line; a packaged game has none.</p>
        </div>
        <div class="panel" data-mode-panel="vp" hidden>
          <p style="margin-top:0"><strong>Game Viewport (Whole Window).</strong> Sends the whole back buffer of the window that shows the game, captured when it is ready to present. In a packaged game that is the game; in Play In Editor it is the whole editor window. The window must be rendering and not minimized. Leave the render target empty.</p>
        </div>
        <div class="panel" data-mode-panel="rt" hidden>
          <p style="margin-top:0"><strong>Texture Render Target 2D.</strong> Sends a render target you provide: fill it with a SceneCapture2D, a <code>Draw Material to Render Target</code> call or any other render-to-texture method. The render target is resolved on the game thread and copied on the render thread.</p>
        </div>
        <div class="panel" data-mode-panel="cam" hidden>
          <p style="margin-top:0"><strong>Camera (since 2.0).</strong> A source of the Spout Sender actor: pick the camera in its Camera section and the scene is rendered again for the stream. The Spout Sender nodes refuse it. The Spout Camera Sender component does the same from the camera itself. See <a href="#camera">Camera Sender</a>.</p>
        </div>
      </div>
    </div>
    <div class="reveal">${C.callout("warn", "Upgrading from a version where Game Viewport was the default", "When an existing node is reconstructed, an unconnected Send Texture From pin holding Game Viewport switches to Game Viewport Only, even if you selected it on purpose. Render-target selections and connected inputs stay. To keep whole-window capture, select Game Viewport (Whole Window) again and save the Blueprint.")}</div>

    <h3 class="block-title reveal">The Spout Sender actor</h3>
    <div class="reveal">${C.leadList([
      "Drag <strong>Spout Sender</strong> from Place Actors (category Spout) into the level and press Play. It sends Game Viewport Only by default; its Details panel has the node's settings plus Output, Camera and Paused.",
      "<strong>Send In Editor</strong> (with Startup Policy Editor and Play) also sends while the level is edited. When Play starts, Play's copy takes the name over; the editor's sender continues when Play ends. See <a href=\"#editor\">Editor Streams</a>.",
      "<strong>Paused</strong> (since 2.0) keeps the name published but sends no new frames: receivers keep the last one and do not lose the stream. <strong>Enabled</strong> off, by contrast, closes the stream.",
      "Status and Publishing say what it is doing: Publishing is true only while frames are actually being published. A newly placed sender gets a unique name (<code>UE Spout Sender</code>, <code>UE Spout Sender 2</code>, ...)."
    ])}</div>

    <h3 class="block-title reveal">Stream name rules</h3>
    <div class="reveal">${C.leadList([
      "The name must match the receiver <strong>exactly</strong>, including case.",
      "Only one sender can own a name at a time. The actor does not start on a name another sender already publishes, and its Status says which.",
      "Sender and receiver entries are tracked separately, so a sender and a receiver in the same project may use the same name without interfering."
    ])}</div>

    <h3 class="block-title reveal">Lifetime</h3>
    <div class="reveal"><p>A node must be called <strong>continuously</strong> (Tick or timer); the actor does this for you. Registration and the last image persist between calls until close. The shared texture is created and resized automatically when the source size or format changes. <code>Close Sender</code> stops a stream; it affects only the sender entry, leaving any receiver with the same name running.</p>
    <div class="stream-status" id="stream-status">
      <span class="ss-dot"></span><span class="ss-text mono">stream alive</span>
      <span class="ss-note">pulses only while Tick / Timer is calling the sender</span>
    </div></div>

    <h3 class="block-title reveal">How the copy works</h3>
    <div class="reveal"><p>By default (the shared-slot path) Unreal copies the source into a plugin-owned slot texture with an ordinary RHI copy, and the plugin's native DirectX 11 device, on the same graphics card, copies the slot into Spout's shared texture under the stream's access lock. No Unreal texture is wrapped for DirectX 11. <code>r.Spout.SharedSlotInterop 0</code> selects the earlier D3D11-on-D3D12 path instead; the choice is made once per process. No CPU readback and no disk or network transfer are involved.</p></div>

    <h3 class="block-title reveal">Colour, alpha and access</h3>
    <div class="reveal">${C.leadList([
      "Without output options the sender changes no pixels: bytes and alpha are shared unchanged. Every 8-bit source is published as plain <code>_UNORM</code>, never <code>_UNORM_SRGB</code>, because Spout 2.007's OpenGL receivers (such as the Spout Demo Receiver) refuse it.",
      "The sRGB format tag is therefore not carried: an sRGB render target and a Force Linear Gamma render target both publish <code>_UNORM</code>. By the Spout convention 8-bit bytes are sRGB-encoded, which receivers on Auto expect; a Force Linear Gamma source needs Color Space Linear on the receiver.",
      "The viewport sources send the back buffer as it is: display (sRGB-encoded) values in 10 bits by default, with the alpha Unreal wrote (0 in a standard scene). Make it opaque with the Alpha output option; a receiving Unreal needs Color Space sRGB.",
      "Each publish takes Spout's cross-process access lock. If a receiver holds the texture, the publish waits at most <code>r.Spout.AccessWaitMs</code> (default 2 ms); if it is still busy, that frame is skipped, the next one is published, and a throttled \"shared-texture access was unavailable\" warning is logged."
    ])}</div>
  `));

  /* ===================== 9. OUTPUT OPTIONS ===================== */
  out.push(C.section("output", `
    ${C.secHead("09", "Workflow", "Output Options",
      "Since 2.0. The Spout Sender actor's <strong>Output</strong> section, the Spout Camera Sender's, and the <strong>Spout Sender With Options</strong> node change how frames are published. With every option at its default the source is published as it is and nothing extra runs; any other value adds one GPU pass per published frame for that name, which writes a copy of the frame with the options applied and publishes that copy.")}
    <div class="tbl-wrap reveal">
      <table class="data">
        <thead><tr><th>Option</th><th>Values</th><th>What it does</th></tr></thead>
        <tbody>${SPOUT.outputOptions.map(o => `<tr><td><b>${o[0]}</b></td><td style="white-space:normal">${o[1]}</td><td>${o[2]}</td></tr>`).join("")}</tbody>
      </table>
    </div>

    <h3 class="block-title reveal">Display and linear values</h3>
    <div class="reveal"><p>Which values a source holds follows the plugin's convention: viewports and 8-bit render targets with their sRGB flag (Force Linear Gamma off) hold sRGB display values; 8-bit render targets with Force Linear Gamma, 10-bit and 16-bit float render targets hold linear values. The Color option converts between the two with the exact sRGB curve, so a 16-bit float Final Color (HDR) render target published as 8-bit shows in a receiver as it does in Unreal, instead of too dark. An 8-bit sRGB render target is read through its sRGB view; publishing it as display values again gives back every byte exactly.</p></div>

    <div class="reveal">${C.callout("tip", "New Spout Senders are opaque", "A Spout Sender placed or spawned since 2.0 starts with Alpha <strong>Auto</strong>, so a viewport stream is opaque, unless its Blueprint class or spawn template sets another Alpha. Spout Senders saved with an earlier version keep Unchanged, and the Spout Sender node is unchanged. Reset to Default on Alpha sets Unchanged, the class default.")}</div>

    <h3 class="block-title reveal">Viewport sources and cost</h3>
    <div class="reveal">${C.leadList([
      "The pass reads a copy of the viewport: Game Viewport Only already makes one; Game Viewport (Whole Window) makes one only for names with options. Options on a viewport source cost one copy and one pass.",
      "A Game Viewport (Whole Window) name whose options start or stop changing its frames is published again, so a receiver sees it restart once.",
      "Measured on one RTX 5080 laptop (UE 5.8, GPU timestamps, medians): the pass took about as long as a plain copy of the frame - 12 µs at 1920x1080 and 40 to 41 µs at 3840x2160 into 8-bit, against 11 and 36 µs for a copy. Qualify it in your own workload.",
      "A frame skipped by Max Frame Rate is not copied (a camera sender does not render it either), and the call still returns true."
    ])}</div>
    <div class="reveal">${C.callout("info", "In Blueprint", "<code>Spout Sender With Options</code> takes an Options input of type Spout Send Options; make it with Make Spout Send Options. Its fields are listed under <a href=\"#api\">Blueprint API</a> (FSpoutSendOptions).")}</div>
  `));

  /* ===================== 10. CAMERA SENDER ===================== */
  out.push(C.section("camera", `
    ${C.secHead("10", "Workflow", "Camera Sender",
      "Since 2.0. Send a camera's view, rendered for the stream by a Scene Capture that follows the camera, while the viewport shows something else.")}
    <div class="grid grid-2 reveal">
      <div class="panel"><h3 class="block-title" style="margin-top:0">${ICON.send(16)} Spout Sender actor, Send From Camera</h3><p style="font-size:14.5px;margin:0">Pick the camera (usually a Cine Camera Actor) in the actor's <strong>Camera</strong> section and set <strong>Camera Resolution</strong>. Show Only and Hidden actor lists choose what is rendered.</p></div>
      <div class="panel"><h3 class="block-title" style="margin-top:0">${ICON.target(16)} Spout Camera Sender component</h3><p style="font-size:14.5px;margin:0">Add it to a camera actor, or to any actor or Blueprint with a camera component (Add &gt; Spout Camera Sender). It sends that camera by itself, with no Spout Sender actor; its <strong>Camera</strong> property can point at another camera. It has the actor's Enabled, Spout Name, Paused, Send In Editor and Output settings.</p></div>
    </div>

    <h3 class="block-title reveal">What it follows</h3>
    <div class="reveal">${C.leadList([
      "Every frame: location, rotation, field of view (a Cine Camera's filmback and focal length), orthographic width and post-process settings, focus and depth of field included.",
      "With <strong>Match Camera Aspect Ratio</strong> on (the default) the height is the width divided by the camera's aspect ratio, so nothing is cropped or stretched.",
      "The camera is rendered as Final Color (with tone curve), linear 16-bit float, and published by default (Publish As Same As Source) as 8-bit display values with Alpha Auto (opaque): what a viewport would show, in the format every receiver accepts. Publish As 16-bit Float sends the linear values instead.",
      "A Scene Capture is not always identical to the main viewport: some screen-space effects, the HUD and UMG widgets are not in it."
    ])}</div>
    <div class="reveal">${C.callout("warn", "Cost", "A camera sender renders the scene once more, at its own resolution; Game Viewport Only does not. Use <strong>Max Frame Rate</strong> to render less often: a skipped frame is not rendered at all.")}</div>
  `));

  /* ===================== 11. RECEIVER WORKFLOW ===================== */
  out.push(C.section("receiver", `
    ${C.secHead("11", "Workflow", "Receiver Workflow",
      "The receiver consumes a stream from any Spout application and exposes it to Unreal as a texture, an optional material and an optional render target copy. Use the <strong>Spout Receiver</strong> actor, with its own screen, or call <strong>Spout Receiver With Material</strong> (recommended for Blueprint) or <strong>Spout Receiver</strong> continuously with a matching name.")}
    <div class="reveal">${C.callout("tip", "The Spout Receiver actor", "Drag <strong>Spout Receiver</strong> from Place Actors into the level and press Play. Its built-in unlit screen shows a sender of another application, or the one named in Sender Name (Choose Running Sender lists them). <strong>Receive In Editor</strong> shows the stream while the level is edited. Its Details panel has the receive settings plus the screen's.", ICON.box(20))}</div>
    <div class="tbl-wrap reveal">
      <table class="data">
        <thead><tr><th>Output</th><th>Type</th><th>Notes</th></tr></thead>
        <tbody>
          <tr><td><code>Out Texture</code></td><td>UTexture2D (by ref)</td><td>Owned by the plugin, created and resized to the stream, updated each call; shared by every consumer of the name.</td></tr>
          <tr><td><code>Out Mat</code></td><td>UMaterialInstanceDynamic (by ref)</td><td>Spout Receiver: created from Input Material on the first call, with Out Texture bound to the parameter. With Spout Receiver With Material you pass your own instance instead.</td></tr>
          <tr><td><code>Optional Output Render Target</code></td><td>UTextureRenderTarget2D (input)</td><td>Also receives each frame; resized automatically, but its pixel format must match the received texture and it must be single-sampled. A mismatched target is left untouched and the mismatch is logged.</td></tr>
        </tbody>
      </table>
    </div>

    <h3 class="block-title reveal">Finding senders</h3>
    <div class="reveal"><p><code>List Spout Senders</code> lists the running senders with size, format, application and whether they run on Unreal's graphics card (<code>Spout Info</code> gives names, widths and heights only). When a receiver stays black, <code>Get Spout Receiver Session Info</code> gives the outcome of its last receive call and the setting to change. The receiver reconnects automatically when the sender appears, opens a new shared handle or changes size.</p>
    ${C.figure("SP-012")}</div>

    <h3 class="block-title reveal">Color Space</h3>
    <div class="reveal">${C.leadList([
      "<strong>Auto</strong> (default) decodes 8-bit frames as sRGB and reads 10-bit and 16-bit float frames as linear.",
      "<strong>Linear</strong> decodes nothing: for a sender of linear 8-bit data, such as a Force Linear Gamma render target.",
      "<strong>sRGB</strong> decodes sRGB-encoded values: 8-bit through the texture sampler, 10-bit into a linear 16-bit float texture. It is refused for 16-bit float frames.",
      "<strong>Receiving an Unreal viewport stream: use sRGB.</strong> The viewport is sent as display values in 10 bits, which Auto reads as linear (too bright). An Optional Output Render Target must then be RGBA16f. HDR back buffers are not decoded."
    ])}</div>

    <h3 class="block-title reveal">Alpha (since 2.0)</h3>
    <div class="reveal"><p><strong>Use</strong> (default) keeps the sender's alpha, <strong>Ignore</strong> makes it 1 (opaque), for senders whose alpha is not an opacity, and <strong>Invert</strong> makes it 1 - alpha, for a sender that publishes inverse opacity (a Scene Capture's, for example). Ignore and Invert rewrite the alpha of each new frame with one small GPU pass, so the material and the output render target get it too; the colour is not touched. On the actor's opaque screen alpha is not visible, so the picture looks the same.</p></div>

    <h3 class="block-title reveal">One session per name</h3>
    <div class="reveal"><p>All graphs and actors receiving one name share one receiver session and one texture. The first accepted receive decides its <strong>Color Space</strong>, <strong>Async Receive</strong> mode and <strong>Alpha</strong>; a call asking for others is refused (Alpha Conflict for alpha) until Close Receiver, while the open session keeps running. A Spout Receiver actor joining a stream opened with other settings uses those and says so in its Status.</p></div>

    <h3 class="block-title reveal">Async Receive</h3>
    <div class="reveal"><p>On by default (an advanced input of both nodes, a setting of the actor). A worker thread takes the sender's texture and waits for the copy, and the render thread only queues a copy of the newest completed image. Turn it off for the synchronous receive, where the render thread waits for each copy. A worker that cannot be created, or that failed, makes the session run synchronously (every receivable format works asynchronously); <code>Get Spout Stream Status</code> reports the requested mode, the effective one and why.</p></div>

    <h3 class="block-title reveal">Receive paths &mdash; <code>r.Spout.GPUReceiver</code></h3>
    <div class="reveal"><p>Both paths produce the same image; the difference is performance only.</p>
    <div class="cvar-grid">
      <div class="cvar-card def">
        <div class="cvar-val">1 <span class="badge">default</span></div>
        <div class="cvar-path">GPU-direct</div>
        <div class="cvar-desc">Opens the sender's shared DX11 texture and copies it into the Unreal destination on the GPU, through a plugin-owned slot by default. No staging texture, no per-frame CPU copy.</div>
      </div>
      <div class="cvar-card">
        <div class="cvar-val">0 <span class="badge legacy">legacy</span></div>
        <div class="cvar-path">CPU readback</div>
        <div class="cvar-desc">Copies into a staging texture, maps it and uploads it. Kept for debugging; more expensive at high resolution. An Async Receive session uses this path too while the value is 0.</div>
      </div>
    </div>
    ${C.callout("info", "Four ways to set it", "In the console, in <code>DefaultEngine.ini</code> under <code>[SystemSettings]</code>, with a <code>-ExecCmds</code> launch argument, or from a Blueprint <code>Execute Console Command</code>. It is read once per receive call, so changes apply on the next call with no restart.")}
    ${C.figure("SP-015")}</div>

    <h3 class="block-title reveal">Frame sampling and access</h3>
    <div class="reveal">${C.leadList([
      "The receiver copies at most once per Unreal frame, and each copy gets the sender's newest frame; Spout does not queue frames. At equal frame rates single frames are skipped and repeated near alignment.",
      "Each copy takes Spout's access lock and waits at most <code>r.Spout.AccessWaitMs</code> (default 2 ms) for a peer; if the texture is still busy, the receiver tries again on a later call and copies the newest frame then."
    ])}</div>
    <div class="reveal">${C.callout("warn", "OutputRenderTarget field is unused", "The <code>OutputRenderTarget</code> field on <code>FSenderStruct</code> is unused. The functional render-target output is the <strong>Optional Output Render Target</strong> pin (and the actor's Output Render Target).")}</div>
  `));

  /* ===================== 12. EDITOR STREAMS & SETTINGS ===================== */
  out.push(C.section("editor", `
    ${C.secHead("12", "Workflow", "Editor Streams & Project Settings",
      "Since 1.1 the Spout Sender and Spout Receiver actors (and the Spout Camera Sender) can also stream while the level is edited, with no Play. The plugin's settings live in <strong>Edit &gt; Project Settings &gt; Plugins &gt; Spout</strong>.")}
    <div class="reveal">${C.steps([
      { t: "Set <code>Project Settings &gt; Plugins &gt; Spout &gt; Startup Policy</code> to <b>Editor and Play</b>." },
      { t: "Turn on <b>Send In Editor</b> on a sender, or <b>Receive In Editor</b> on a receiver." },
      { t: "Keep a level viewport <b>Realtime</b> (Ctrl+R). In the editor, Game Viewport Only sends the level editor's active viewport, Game Viewport (Whole Window) the level editor's window; a render target is sent as during Play." }
    ])}</div>
    <div class="reveal">${C.leadList([
      "Without a Realtime level viewport Unreal does not update the level: the streams pause, and Status starts with \"Paused: no level viewport is Realtime\".",
      "They also pause while Unreal is in the background with Editor Preferences &gt; General &gt; Performance &gt; <strong>Use Less CPU when in Background</strong> on (Unreal's default). Status then names that setting; turning it off keeps editor streams running while you watch the receiving application.",
      "When Play starts, Play's copy of a sender takes the name over and the editor's sender continues when Play ends; Play's copy of a receiver shares the editor receiver's stream. Closing a level closes the streams its actors used.",
      "The Spout Sender node itself sends only while the game runs."
    ])}</div>

    <h3 class="block-title reveal">Project Settings &gt; Plugins &gt; Spout</h3>
    <div class="tbl-wrap reveal">
      <table class="data">
        <thead><tr><th>Setting</th><th>Default</th><th>What it does</th></tr></thead>
        <tbody>${SPOUT.projectSettings.map(s => `<tr><td><b>${s[0]}</b></td><td class="mono" style="font-size:12.5px">${s[1]}</td><td>${s[2]}</td></tr>`).join("")}</tbody>
      </table>
    </div>
    <div class="reveal">${C.callout("info", "Priority", "The page sets the console variables at project-setting priority: a value given in a <code>[ConsoleVariables]</code> ini section, on the command line or in the console takes precedence, and the editor logs which variable kept such a value. Settings are saved in the project's <code>DefaultEngine.ini</code>.")}</div>
  `));

  /* ===================== 13. SCENECAPTURE2D ===================== */
  out.push(C.section("scenecapture", `
    ${C.secHead("13", "Workflow", "SceneCapture2D & Render Target Notes",
      "The single most common cause of a black output. Get the Capture Source right and most problems disappear.")}
    <div class="reveal sc-split">
      <div class="sc-good">
        <div class="sc-tag good">${ICON.check(14)} Use this</div>
        <div class="sc-val">Final Color (HDR) in Linear Working Color Space</div>
        <div class="sc-note">A starting point to qualify with your rendering pipeline.</div>
      </div>
      <div class="sc-bad">
        <div class="sc-tag bad">${ICON.warn(14)} Qualify separately</div>
        <div class="sc-val">SceneColor (HDR) and other sources</div>
        <div class="sc-note">Output depends on the capture pipeline, exposure, post-processing, alpha and target format. The plugin does not tone-map.</div>
      </div>
    </div>
    <div class="reveal"><p>Recommended render target format: <code>RGBA8 sRGB</code> (start here). <code>RGB10A2</code> is also tested and useful to reduce banding. The tested combination is Final Color (HDR) in Linear Working Color Space with an RGBA8 sRGB render target.</p></div>
    <div class="reveal">${C.callout("tip", "Output options help (since 2.0)", "With a 16-bit float render target, Publish As 8-bit or Color sRGB sends display values that other applications show correctly. A capture's alpha is inverse opacity (0 where something was drawn): Alpha Invert turns it into opacity, Alpha Opaque ignores it. To send a camera, the <a href=\"#camera\">Camera Sender</a> sets this up for you.")}</div>

    <h3 class="block-title reveal">Black-output checklist</h3>
    <div class="reveal panel" id="black-checklist">
      ${["Check the source render target inside Unreal before sharing it, with a known visible scene and exposure.",
         "The render target is assigned to the SceneCapture2D Texture Target.",
         "The SceneCapture2D is capturing: enabled and pointed at visible geometry.",
         "You are sending the same render target asset you assigned to the capture.",
         "The render target format is RGBA8 sRGB (or another tested format)."].map(t => `
        <label class="ts-check chk" style="display:flex;width:100%;margin-bottom:8px;border-radius:8px">
          <span class="box">${ICON.check(11)}</span><span>${t}</span>
        </label>`).join("")}
    </div>
    <div class="reveal"><p style="font-size:14px;color:var(--muted)">A SceneCapture2D can capture every frame, which is expensive. If you do not need full frame rate, capture and send less often and consider a smaller render target.</p></div>
  `));

  /* ===================== 14. MATERIALS ===================== */
  out.push(C.section("materials", `
    ${C.secHead("14", "Workflow", "Materials",
      "Drive a material from the received stream. Your material needs a <strong>Texture Parameter</strong> whose name matches what you pass to the node.")}
    <div class="reveal">${C.steps([
      { t: "Create a material with a Texture Parameter. The example content has <code>M_SpoutMaterial</code> (lit) and <code>M_SpoutDisplayUnlit</code> (unlit: the level's lights do not change the picture)." },
      { t: "Name the parameter. If you leave <code>Texture Parameter Name</code> empty, the plugin uses <code>SpoutTexture</code> - so naming the parameter <code>SpoutTexture</code> matches the default." },
      { t: "<b>Spout Receiver With Material</b> (recommended): create a dynamic material instance once with Create Dynamic Material Instance, keep it in a variable, and pass it to Consumer Material on each receive." },
      { t: "Or <b>Spout Receiver</b>: pass the material as Input Material; on the first call the plugin creates a dynamic instance, binds Out Texture to the parameter and returns it as Out Mat." },
      { t: "Apply the material instance to a mesh with Set Material." }
    ])}</div>
    ${C.figure("SP-010")}
    <div class="reveal">${C.callout("tip", "No material needed?", "Pass no material and use the received texture directly, or use the Optional Output Render Target. Release Receiver Material Binding detaches one material while the stream keeps running.")}</div>
  `));

  /* ===================== 15. MEDIA FRAMEWORK ===================== */
  out.push(C.section("media", `
    ${C.secHead("15", "Workflow", "Media Framework",
      "Since 2.0. Play a Spout sender in a Media Player and its Media Texture, or publish a viewport or a render target through Media Capture. Same senders, formats, colour handling and limits as the rest of the plugin.")}
    <div class="grid grid-2 reveal">
      <div class="panel"><h3 class="block-title" style="margin-top:0">${ICON.receive(16)} Spout Media Source</h3><p style="font-size:14.5px;margin:0">Content Browser &gt; Add &gt; Media &gt; <strong>Spout Media Source</strong>. Set <strong>Sender Name</strong>, then call <strong>Open Source</strong> on a Media Player with it. The player's Media Texture shows the stream wherever a texture is used: materials, meshes, UMG widgets. Color Space, Alpha and Async Receive work as on the receive nodes.</p></div>
      <div class="panel"><h3 class="block-title" style="margin-top:0">${ICON.send(16)} Spout Media Output</h3><p style="font-size:14.5px;margin:0">Content Browser &gt; Add &gt; Media &gt; <strong>Spout Media Output</strong>. Set <strong>Sender Name</strong> (empty uses the asset's name) and optionally <strong>Output Options</strong>. Call <strong>Create Media Capture</strong>, keep the result in a variable, then <strong>Capture Active Scene Viewport</strong> or <strong>Capture Texture Render Target 2D</strong>. <strong>Stop Capture</strong> closes the sender.</p></div>
    </div>

    <h3 class="block-title reveal">Playback</h3>
    <div class="reveal">${C.leadList([
      "A sender is a live stream: no duration, no seeking, no audio. Play and Pause are the only controls; Pause keeps the current frame.",
      "Every engine frame the player takes the newest frame the sender has published, and the Media Texture follows the sender's size.",
      "While the sender is missing the Media Texture keeps its last frame and the player keeps looking; frames resume as soon as the sender runs again. The reason is logged once under <code>LogSpoutMedia</code>.",
      "Media Players, Spout Receiver actors and receive nodes can show one sender together: they share one receiver, and the first one fixes its Color Space and Alpha. Give them all the same settings.",
      "<strong>Open Url</strong> with <code>spout://</code> and the sender name exactly as the sender spells it (for example <code>spout://TouchDesigner</code>) plays a sender without a Spout Media Source asset, with the default settings."
    ])}</div>

    <h3 class="block-title reveal">What the output publishes</h3>
    <div class="reveal">${C.leadList([
      "The whole viewport or render target at its own size. Use <strong>Output Size</strong> in the output options for another size; Media Capture refuses a Custom crop that starts away from the top-left corner.",
      "The source's format when Spout can share it (RGBA8, BGRA8, RGB10A2, RGBA16F); other 8-bit formats as BGRA8 and wider ones as RGBA16F, unless <strong>Publish As</strong> says otherwise.",
      "A new Spout Media Output starts with Alpha <strong>Auto</strong>: a captured viewport is published opaque, a render target with its own alpha."
    ])}</div>
    <div class="reveal">${C.callout("info", "A warning you can ignore", "When a render target's format differs from the project's back-buffer format, Media Capture logs once that the render target \"will be automatically converted\". With a Spout Media Output nothing is converted: the plugin receives the render target in its own format.")}</div>
    <div class="reveal">${C.callout("tip", "Which one to use", "The Media assets suit projects already built around Media Players and Media Capture. For a texture in a material or a render target, the Spout Receiver actor and the receive nodes are lighter: the Media path adds a copy into the player's frame and the Media Texture's own pass. The Media Output reads nothing back to the CPU and does not wait for the graphics card.")}</div>
  `));

  return out.join("\n");
};

/* hero bridge SVG with animated packets */
function heroBridge() {
  const stages = [
    { x: 60, label: "UNREAL", name: "Engine" },
    { x: 215, label: "D3D12", name: "RHI" },
    { x: 370, label: "SLOT", name: "GPU copy" },
    { x: 525, label: "SPOUT", name: "D3D11" }
  ];
  return `
  <svg viewBox="0 0 640 300" class="bridge-svg" preserveAspectRatio="xMidYMid meet">
    <defs>
      <linearGradient id="line-grad" x1="0" y1="0" x2="1" y2="0">
        <stop offset="0" stop-color="var(--accent-deep)"/>
        <stop offset="1" stop-color="var(--accent)"/>
      </linearGradient>
    </defs>
    <line x1="60" y1="150" x2="600" y2="150" stroke="var(--line)" stroke-width="1.5"/>
    <line x1="60" y1="150" x2="600" y2="150" stroke="url(#line-grad)" stroke-width="2" class="bridge-flowline"/>
    ${stages.map(s => `
      <g class="bridge-node">
        <rect x="${s.x - 42}" y="118" width="84" height="64" rx="10" fill="var(--panel)" stroke="var(--line)"/>
        <circle cx="${s.x}" cy="150" r="4" fill="var(--accent)" class="node-dot"/>
        <text x="${s.x}" y="140" text-anchor="middle" class="bn-label">${s.label}</text>
        <text x="${s.x}" y="170" text-anchor="middle" class="bn-name">${s.name}</text>
      </g>`).join("")}
    <g class="bridge-out">
      <rect x="560" y="118" width="74" height="64" rx="10" fill="var(--panel-2)" stroke="var(--accent-deep)"/>
      <text x="597" y="144" text-anchor="middle" class="bn-label" fill="var(--accent)">EXT APP</text>
      <text x="597" y="166" text-anchor="middle" class="bn-name">TD / VJ</text>
    </g>
    <g class="packets"></g>
  </svg>`;
}
