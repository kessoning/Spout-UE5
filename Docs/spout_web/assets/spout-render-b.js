// Copyright (c) 2025-2026 Giovanni Muzio (Kesson)
// SPDX-License-Identifier: MIT
// Spout plugin for Unreal Engine 5 - https://github.com/kessoning/Spout-UE5

/* SpoutPlugin Docs — render part B: quick-start cards + reference sections (15-23) */

/* ---- Quick-start card data (each becomes an anchored card; Docs/QUICK_START.md) ---- */
window.QS_CARDS = [
  {
    id: "qs-actors", num: "04", kicker: "QUICK START 04", glyph: ICON.box(22),
    name: "No Blueprint: drag-and-drop actors",
    intro: "The quickest way to send and receive: two actors from the Place Actors panel, no Blueprint and no code. The sender sends the game (Game Viewport Only); the receiver shows a stream on its own screen in the level.",
    flow: [{label:"PANEL",name:"Place Actors"},{label:"ACTOR",name:"Spout Sender"},{label:"OUT",name:"Any Spout app"}],
    steps: [
      { t: "Open Place Actors and choose the <code>Spout</code> category (under More when the panel is short, or search \"Spout\")." },
      { t: "Drag <b>Spout Sender</b> into the level to send the game (Game Viewport Only)." },
      { t: "Drag <b>Spout Receiver</b> into the level to show a sender of another application on a screen in the level, or type a Sender Name in its Details panel, or pick one from Choose Running Sender." },
      { t: "Press Play." },
      { t: "Optional, to stream while you edit the level without Play: set <code>Project Settings &gt; Plugins &gt; Spout &gt; Startup Policy</code> to <b>Editor and Play</b> and turn on <b>Send In Editor</b> or <b>Receive In Editor</b>. The level viewport must be Realtime (Ctrl+R)." },
      { t: "Optional, to send a camera instead of the game view: set the sender's <b>Send From</b> to <b>Camera</b> and pick a Cine Camera Actor, or add a <b>Spout Camera Sender</b> component to the camera itself. The sender's <b>Output</b> section sets alpha, 8-bit or 16-bit float, colours, size and a frame-rate cap." }
    ],
    mistake: "Editor streams pause when no level viewport is Realtime, and while Unreal is in the background with Use Less CPU when in Background on. The actor's Status says which; turn that preference off to keep them running while you watch the other application.",
    optional: "A Spout Sender placed since 2.0 sends an opaque picture (Alpha Auto): many applications show Unreal's default viewport alpha of 0 as transparent.",
    figs: ["SP-011"]
  },
  {
    id: "qs-viewport", num: "05", kicker: "QUICK START 05", glyph: ICON.monitor(22),
    name: "Send the Game Viewport",
    intro: "Get Unreal's rendered image into another application from a Blueprint. Game Viewport Only, the default, sends the game without the editor around it; Game Viewport (Whole Window) sends the whole window.",
    flow: [{label:"UE",name:"Game Viewport"},{label:"NODE",name:"Spout Sender"},{label:"OUT",name:"UnrealViewport"}],
    steps: [
      { t: "Create a Blueprint Actor (or open the Level Blueprint) and open its Event Graph." },
      { t: "Right-click the canvas, search \"Spout Sender\" and place the node." },
      { t: "Connect <code>Event Tick</code> (or a timer) to it. It must be called continuously; registration persists until close." },
      { t: "Set <code>Spout Name</code> to a unique, stable name, for example <code>UnrealViewport</code>. The receiver must use this exact name." },
      { t: "Leave <code>Send Texture From</code> at <code>Game Viewport Only</code>, or choose <code>Game Viewport (Whole Window)</code> for the whole window." },
      { t: "Leave <code>Texture Render Target 2D</code> empty - it is ignored for the viewport sources." },
      { t: "If the actor is a Blueprint Actor, place one instance in the level so its graph runs." },
      { t: "Play, then choose <code>UnrealViewport</code> in your external Spout receiver (for example a Spout In TOP in TouchDesigner)." }
    ],
    mistake: "Game Viewport Only sends only while the game is running: outside Play the node returns false. The window must be rendering and not minimized. If the receiving application shows the picture transparent, use Spout Sender With Options with Alpha Opaque.",
    optional: "Drive the sender from a looping timer instead of Tick to send fewer frames: put the Spout Sender call in a function or custom event and trigger it with Set Timer by Event.",
    figs: ["SP-017", "SP-005", "SP-011", "SP-018"]
  },
  {
    id: "qs-rendertarget", num: "06", kicker: "QUICK START 06", glyph: ICON.target(22),
    name: "Send a Render Target",
    intro: "Sending a render target gives you control over exactly what is shared - a specific view, a clean feed without UI, or a custom resolution. The usual way to fill one is a SceneCapture2D actor.",
    flow: [{label:"CAPTURE",name:"SceneCapture2D"},{label:"RT",name:"RenderTarget2D"},{label:"NODE",name:"Spout Sender"}],
    steps: [
      { t: "Create a <code>TextureRenderTarget2D</code> asset (<code>RGBA8 sRGB</code> recommended), or call Create Texture Render Target 2D at runtime. That node defaults to Force Linear Gamma = true, which stores linear values: set the receiver's Color Space to Linear, or turn Force Linear Gamma off." },
      { t: "Place a <code>SceneCapture2D</code> actor in the level and aim it at what you want to send." },
      { t: "In its Details, set <code>Texture Target</code> to the render target from step 1." },
      { t: "Set <code>Capture Source</code> to <b>Final Color (HDR) in Linear Working Color Space</b>. Qualify other capture sources with known pixels and a matching receiver colour space." },
      { t: "On Event Tick or a timer, call <code>Spout Sender</code> with <code>Send Texture From</code> = <code>TextureRenderTarget2D</code> and the same render target on <code>Texture Render Target 2D</code>." },
      { t: "Set a <code>Spout Name</code> and view the stream in your external application." }
    ],
    mistake: "If the output is black, the cause is almost always the Capture Source in step 4. See section 13 for the full black-output checklist.",
    warnMistake: true,
    optional: "A 16-bit float render target that looks too dark in other applications holds linear values: send it with Spout Sender With Options, Publish As 8-bit or Color sRGB. To send a camera's view, the Camera Sender (section 10) needs no render target at all.",
    figs: ["SP-008", "SP-007", "SP-006"]
  },
  {
    id: "qs-receive", num: "07", kicker: "QUICK START 07", glyph: ICON.receive(22),
    name: "Receive a Spout Stream",
    intro: "Pull a stream from any Spout application into Unreal from a Blueprint. You get a live texture, and optionally a material instance and a render target copy. (The Spout Receiver actor does all of this with no Blueprint.)",
    flow: [{label:"EXT",name:"TouchDesigner"},{label:"NODE",name:"Spout Receiver"},{label:"USE",name:"Mesh / Material"}],
    reverse: false,
    steps: [
      { t: "On Event Tick or a timer, place a <code>Spout Receiver</code> node." },
      { t: "Set <code>Spout Name</code> to exactly match the sender, including case." },
      { t: "Optionally set <code>Input Material</code> to a base material and <code>Texture Parameter Name</code> to a texture parameter in it (see Materials). Leave both empty for the texture only." },
      { t: "Optionally expand the advanced pins: <code>Optional Output Render Target</code> (its format must match the stream), <code>Color Space</code>, <code>Async Receive</code> and <code>Alpha</code>." },
      { t: "Receiving another Unreal's viewport stream? Set <code>Color Space</code> to <b>sRGB</b>: the viewport is sent as 10-bit display values, which Auto reads as linear (too bright)." },
      { t: "Branch on the return value, and validate <code>Out Mat</code> / <code>Out Texture</code> before using them - the sender may not be running yet." },
      { t: "Apply <code>Out Mat</code> to a mesh (Set Material), or sample <code>Out Texture</code> directly." }
    ],
    mistake: "If the receiver returns false or the image stays black, check the name first, then call Get Spout Receiver Session Info with the same name: it gives the outcome of the last receive call and the setting to change.",
    optional: "In Blueprint, Spout Receiver With Material is the recommended variant: create a material instance once, keep it in a variable and pass it on each receive.",
    figs: ["SP-009"]
  }
];

window.renderQuickStartCards = function () {
  return QS_CARDS.map(c => `
    <article class="qs-card" id="${c.id}" data-screen-label="${c.id}">
      <div class="qs-head" role="button" tabindex="0" aria-expanded="false">
        <div class="qs-glyph">${c.glyph}</div>
        <div class="qs-meta">
          <div class="qs-kicker mono">${c.kicker}</div>
          <div class="qs-name">${c.name} <a class="anchor-link" data-anchor>#</a></div>
        </div>
        <span class="qs-chev">${ICON.chevron(20)}</span>
      </div>
      <div class="qs-body"><div><div class="qs-inner">
        <p style="margin-top:14px">${c.intro}</p>
        ${C.flow(c.flow, c.reverse)}
        <h3 class="block-title">Build it</h3>
        ${C.steps(c.steps)}
        ${C.callout(c.warnMistake ? "error" : "warn", "Common mistake", c.mistake)}
        ${c.optional ? C.callout("tip", "Optional", c.optional) : ""}
        ${c.figs.map(f => C.figure(f)).join("")}
      </div></div></div>
    </article>`).join("");
};

/* ========================================================== */
window.RENDER_B = function () {
  const out = [];
  const yes = '<span class="pill" style="color:var(--success)"><span class="dot" style="background:var(--success);box-shadow:0 0 7px rgba(var(--success-rgb),.8)"></span>Yes (Info nodes)</span>';

  /* ===================== 16. API ===================== */
  out.push(C.section("api", `
    ${C.secHead("16", "Reference", "Blueprint API Reference",
      "All nodes are static functions on <code>USpoutBPFunctionLibrary</code>, category Spout, and require the game thread. The signatures below are the source of truth; Blueprint pin names match the parameter names. The same functions, and the actors, are available from C++.")}
    <div class="api-toolbar reveal">
      <div class="api-search">${ICON.search(16)}<input type="text" id="api-search-input" placeholder="Search nodes, parameters, types..." aria-label="Search API nodes"></div>
      <div class="api-filters" id="api-filters">
        <button class="fchip active" data-filter="all">All</button>
        <button class="fchip" data-filter="sender">Sender</button>
        <button class="fchip" data-filter="receiver">Receiver</button>
        <button class="fchip" data-filter="info">Info &amp; status</button>
        <button class="fchip" data-filter="utility">Utility</button>
      </div>
    </div>
    <div id="api-list" class="reveal"></div>
    <p class="ts-empty" id="api-empty" style="display:none">No nodes match your search.</p>

    <h3 class="block-title reveal">Enums</h3>
    <div class="grid grid-2 reveal">
      ${SPOUT.enums.map(e => `<div class="panel"><div class="mono" style="color:var(--accent);font-size:13px;margin-bottom:8px">${e.name}</div><div style="display:flex;gap:8px;flex-wrap:wrap">${e.values.map(v => `<span class="pill">${v}</span>`).join("")}</div>${e.note ? `<p style="font-size:13px;color:var(--muted);margin:10px 0 0">${e.note}</p>` : ""}</div>`).join("")}
    </div>

    <h3 class="block-title reveal">Struct &mdash; <code>FSpoutSendOptions</code> <span class="pill" style="margin-left:6px">2.0</span></h3>
    <div class="reveal"><p style="font-size:14.5px">How a sender publishes its frames: the Options input of Spout Sender With Options, and the Output section of the Spout Sender actor and the Spout Camera Sender. Make it with Make Spout Send Options. The defaults send the source as it is, with no extra work.</p></div>
    <div class="reveal tbl-wrap">
      <table class="data">
        <thead><tr><th>Field</th><th>Type</th><th>Default</th><th>Meaning</th></tr></thead>
        <tbody>${SPOUT.sendOptionsFields.map(f => `<tr><td><code>${f[0]}</code></td><td>${C.esc(f[1])}</td><td class="mono" style="font-size:12.5px">${f[2]}</td><td>${f[3]}</td></tr>`).join("")}</tbody>
      </table>
    </div>

    <h3 class="block-title reveal">Struct &mdash; <code>FSpoutCameraData</code> <span class="pill" style="margin-left:6px">2.0</span></h3>
    <div class="reveal"><p style="font-size:14.5px">The view a camera sender rendered a frame with, read by Get Spout Camera Data and Parse Spout Camera Data. All fields are read-only in Blueprint.</p></div>
    <div class="reveal tbl-wrap">
      <table class="data">
        <thead><tr><th>Field</th><th>Type</th><th>Meaning</th></tr></thead>
        <tbody>${SPOUT.cameraDataFields.map(f => `<tr><td><code>${f[0]}</code></td><td>${C.esc(f[1])}</td><td>${f[2]}</td></tr>`).join("")}</tbody>
      </table>
    </div>

    <h3 class="block-title reveal">Struct &mdash; <code>FSenderStruct</code></h3>
    <div class="reveal tbl-wrap">
      <table class="data">
        <thead><tr><th>Field</th><th>Type</th><th>Filled by plugin?</th></tr></thead>
        <tbody>${SPOUT.structFields.map(f => `<tr><td><code>${f[0]}</code></td><td>${C.esc(f[1])}</td><td>${f[2] ? yes : '<span style="color:var(--muted)">No</span>'}</td></tr>`).join("")}</tbody>
      </table>
    </div>
    <div class="reveal">${C.callout("warn", "Rely on four fields only", "From Spout Info and Get Sender Info (both deprecated), rely only on <code>Name</code>, <code>Width</code>, <code>Height</code> and <code>bIsAlive</code>. The remaining fields are for your own Blueprint use. List Spout Senders (<code>FSpoutSenderInfo</code>) also gives format, application and GPU.")}</div>
  `));

  /* ===================== 17. ACTORS & COMPONENT ===================== */
  out.push(C.section("actors", `
    ${C.secHead("17", "Reference", "Actors & Component",
      "The Spout Sender and Spout Receiver actors (Place Actors, category Spout) and the Spout Camera Sender component call the functions above, with no Blueprint. Everything here can also be read and set from Blueprint. Plugin-wide controls (<code>r.Spout.*</code>, Set Max Senders) are not per-actor settings.")}
    ${SPOUT.actors.map(a => `
      <h3 class="block-title reveal" id="${a.id}">${ICON[a.icon] ? ICON[a.icon](16) : ""} ${a.name} <code style="font-size:13px">${a.cls}</code></h3>
      <div class="reveal"><p style="font-size:14.5px">${a.intro}</p></div>
      <div class="reveal tbl-wrap">
        <table class="data">
          <thead><tr><th>Details setting</th><th>Default</th><th>Same as / notes</th></tr></thead>
          <tbody>${a.rows.map(r => `<tr><td><b>${r[0]}</b></td><td>${r[1]}</td><td>${r[2]}</td></tr>`).join("")}</tbody>
        </table>
      </div>
      <div class="reveal">${C.leadList(a.notes)}</div>`).join("")}
  `));

  /* ===================== 18. EXAMPLES ===================== */
  out.push(C.section("examples", `
    ${C.secHead("18", "Reference", "Example Content",
      "The plugin ships working examples in its <code>Examples</code> folder and the materials it uses in <code>Materials</code>. Place both example Blueprints in a level and press Play: they connect through the name <code>UESpout_Test_Example</code>.")}
    <div class="grid grid-2 reveal">
      ${SPOUT.examples.map(e => `<div class="panel" style="display:flex;gap:14px;align-items:flex-start;padding:18px">
        <span style="color:var(--accent);flex:none">${(n => n.startsWith("BP_") ? ICON.box(20) : n.startsWith("M_") ? ICON.swatch(20) : n.startsWith("T_") ? ICON.image(20) : ICON.target(20))(e[0].split("/").pop())}</span>
        <div><div class="mono" style="color:var(--ink);font-size:14px;font-weight:600">${e[0]}</div><div style="font-size:13.5px;color:var(--muted);margin-top:3px">${e[1]}</div></div>
      </div>`).join("")}
    </div>
    <div class="reveal">${C.callout("tip", "Show Plugin Content", "Enable <strong>Show Plugin Content</strong> in the Content Browser settings to see these assets. To receive another sender with the receiver example, change its Spout Name in the Details panel.")}</div>
    <div class="reveal">${C.callout("info", "Projects saved with 1.x", "The examples and materials used to be in <code>/SpoutPlugin/Content</code>, and three had other names (<code>BP_SpoutSenderExample_</code>, <code>RT_SpoutSenderTest_</code>, <code>RT_SpoutReceiverTest</code>). References saved in your assets and levels are redirected to the new paths when the project loads; resave those assets to store the new paths. Paths written as text in C++ or config files are not rewritten, so update them by hand.")}</div>
    ${C.figure("SP-016")}
  `));

  /* ===================== 19. PACKAGING ===================== */
  out.push(C.section("packaging", `
    ${C.secHead("19", "Reference", "Packaging & Distribution",
      "Spout.dll is staged as a runtime dependency to <code>$(BinaryOutputDir)</code>: the plugin's <code>Binaries/Win64</code> for project builds and release ZIPs, next to the game executable in a packaged game. The DLL is delay-loaded, so the module loads even when it resolves late.")}
    <div class="reveal pkg-diagram">
      ${["Binaries", "Content", "Docs", "Intermediate", "Resources", "Shaders", "Source", ".uplugin"].map((p,i) => `<div class="pkg-item" style="--d:${i*0.06}s"><span class="pkg-ic">${ICON.folder(18)}</span><span class="mono">${p}${p==="Binaries"?' <span class="pkg-note">(with Spout.dll)</span>':''}</span></div>`).join('<div class="pkg-link"></div>')}
    </div>
    <div class="reveal">${C.leadList([
      "A release folder contains Binaries (with Spout.dll), Content, Docs, Intermediate, Resources, Shaders, Source (with the Spout SDK under ThirdParty), LICENSE, THIRD_PARTY_NOTICES.md, README.md and SpoutPlugin.uplugin.",
      "<strong>Keep Source/.</strong> Unreal Build Tool reads the module's .Build.cs on every compile and package, even with the prebuilt binaries; a source-less copy fails with \"Could not find definition for module 'SpoutPlugin'\". <code>Intermediate/Build</code> is kept as BuildPlugin produces it.",
      "<strong>Packaging a game</strong> is supported with Visual Studio 2022 (C++ workload, MSVC toolchain, a supported Windows SDK). In a Blueprint-only project with the plugin in its Plugins/ folder, add a C++ class (Tools &gt; New C++ Class) before packaging (verified workaround). The packaged game must run on DirectX 12.",
      "Releases are built per engine version with <code>RunUAT BuildPlugin ... -TargetPlatforms=Win64 -Rocket</code>; the repository's <code>build.ps1</code> does this for UE 5.3 through 5.9. A binary built for one engine version will not load in another.",
      "Distribution: free precompiled ZIPs on GitHub Releases, one per engine version; <a href='https://www.fab.com/listings/ff45ced8-4700-4b23-8683-6bf187c05a56'>Fab</a>; the source on GitHub. Patreon is optional support, never required for a download."
    ])}</div>
    <h3 class="block-title reveal">Clean rebuild after an engine upgrade</h3>
    <div class="reveal"><p>Delete these four folders, regenerate project files and rebuild from scratch:</p>
    ${C.code(["Project/Binaries", "Project/Intermediate", "Plugins/SpoutPlugin/Binaries", "Plugins/SpoutPlugin/Intermediate"].join("\n"), {raw:true})}</div>
  `));

  /* ===================== 20. PERFORMANCE ===================== */
  out.push(C.section("performance", `
    ${C.secHead("20", "Reference", "Performance Notes",
      "Cost scales with texture resolution on both send and receive. Start lower and raise as needed.")}
    <div class="reveal panel cost-meter" id="cost-meter">
      <div class="mono" style="color:var(--muted);font-size:12px;margin-bottom:14px">RELATIVE PER-FRAME COST BY RESOLUTION</div>
      <div class="cost-row"><span class="cr-label">720p</span><div class="cost-bar"><div class="cost-fill" data-w="22"></div></div><span class="cost-val">light</span></div>
      <div class="cost-row"><span class="cr-label">1080p</span><div class="cost-bar"><div class="cost-fill" data-w="40"></div></div><span class="cost-val">baseline</span></div>
      <div class="cost-row"><span class="cr-label">1440p</span><div class="cost-bar"><div class="cost-fill" data-w="64"></div></div><span class="cost-val">heavier</span></div>
      <div class="cost-row hot"><span class="cr-label">4K</span><div class="cost-bar"><div class="cost-fill" data-w="100"></div></div><span class="cost-val">far heavier</span></div>
    </div>
    <div class="reveal">${C.leadList(SPOUT.performance)}</div>
  `));

  /* ===================== 21. LIMITATIONS ===================== */
  out.push(C.section("limitations", `
    ${C.secHead("21", "Reference", "Limitations",
      "Honest constraints: the boundaries of what Spout and this plugin do today. The full list, with measurements, is in the plugin's LIMITATIONS page.")}
    <div class="grid grid-2 reveal">
      ${SPOUT.limitations.map(l => `<div class="lim-card"><span class="ld"></span><p>${l}</p></div>`).join("")}
    </div>
  `));

  /* ===================== 22. TROUBLESHOOTING ===================== */
  out.push(C.section("troubleshooting", `
    ${C.secHead("22", "Reference", "Troubleshooting",
      "Search a symptom, or run the first-checks panel. Every row opens to its fix. The plugin logs to <code>LogSpoutPlugin</code>, so <code>Saved/Logs/&lt;Project&gt;.log</code> is the first place to look.")}
    <h3 class="block-title reveal" style="margin-top:0">First checks</h3>
    <div class="ts-firstchecks reveal" id="ts-firstchecks">
      ${SPOUT.firstChecks.map(c => `<span class="ts-check" tabindex="0" role="checkbox" aria-checked="false"><span class="box">${ICON.check(11)}</span>${c}</span>`).join("")}
    </div>
    <div class="api-search reveal" style="margin:18px 0">${ICON.search(16)}<input type="text" id="ts-search" placeholder="Search symptoms..." aria-label="Search troubleshooting" style="flex:1;background:none;border:none;color:var(--ink);font-family:var(--sans);font-size:14px;outline:none"></div>
    <div id="ts-list" class="reveal"></div>
    <p class="ts-empty" id="ts-empty" style="display:none">No symptoms match.</p>
    ${C.figure("SP-014")}
  `));

  /* ===================== 23. BEST PRACTICES ===================== */
  out.push(C.section("bestpractices", `
    ${C.secHead("23", "Reference", "Best Practices",
      "Habits that keep a Spout pipeline stable from prototype to show.")}
    <div class="grid grid-2 reveal">
      ${SPOUT.bestPractices.map((b,i) => `<div class="bp-card"><span class="bp-num">${String(i+1).padStart(2,"0")}</span><p>${b}</p></div>`).join("")}
    </div>
  `));

  /* ===================== 24. APPENDIX ===================== */
  const deps = [
    ["SpoutPlugin", "Runtime", ["Core", "CoreUObject", "DeveloperSettings", "Engine", "RHI", "RenderCore"], ["ApplicationCore", "Slate", "SlateCore", "Projects", "SpoutPluginShaders", "D3D12RHI", "D3D11RHI"]],
    ["SpoutPluginShaders", "Runtime", ["Core", "RHI", "RenderCore"], ["Projects"]],
    ["SpoutPluginEditor", "Editor", [], ["Core", "CoreUObject", "Engine", "UnrealEd", "PlacementMode", "Slate", "SlateCore", "Projects", "SpoutPlugin"]]
  ];
  out.push(C.section("appendix", `
    ${C.secHead("24", "Reference", "Appendix & Glossary",
      "File structure, modules and dependencies, attribution, license, and the terms used throughout this site.")}
    <h3 class="block-title reveal" style="margin-top:0">File structure</h3>
    <div class="reveal panel"><div class="ftree">
<span class="dir">SpoutPlugin.uplugin</span>
<span class="dir">Source/SpoutPlugin/</span>          <span class="note">runtime module: public API (Public/), implementation (Private/)</span>
<span class="dir">Source/SpoutPluginShaders/</span>   <span class="note">runtime module: global shaders (10-bit sRGB decode, send options, receive alpha)</span>
<span class="dir">Source/SpoutPluginEditor/</span>    <span class="note">editor module: Place Actors registration, editor streams</span>
<span class="dir">Source/ThirdParty/Spout/</span>     <span class="note">Spout SDK headers, Spout.lib, Spout.dll</span>
<span class="dir">Shaders/</span>                     <span class="note">shader source</span>
<span class="dir">Content/</span>                     <span class="note">examples and the receiver actor's screen material</span>
<span class="dir">Resources/</span>                   <span class="note">plugin icon, and the editor's icons of the Spout actors and component</span>
<span class="dir">Docs/</span>                        <span class="note">documentation and the user manual</span>
    </div></div>

    <h3 class="block-title reveal">Modules & dependencies</h3>
    <div class="grid grid-2 reveal">
      ${deps.map(d => `<div class="panel"><div class="mono" style="color:var(--accent);font-size:12px;margin-bottom:8px">${d[0].toUpperCase()} &middot; ${d[1].toUpperCase()}</div>
        ${d[2].length ? `<div style="font-size:12px;color:var(--muted);margin-bottom:6px">Public</div><div style="display:flex;gap:6px;flex-wrap:wrap;margin-bottom:10px">${d[2].map(x=>`<span class="pill">${x}</span>`).join("")}</div>` : ""}
        <div style="font-size:12px;color:var(--muted);margin-bottom:6px">Private</div><div style="display:flex;gap:6px;flex-wrap:wrap">${d[3].map(x=>`<span class="pill">${x}</span>`).join("")}</div></div>`).join("")}
    </div>
    <div class="reveal"><p style="font-size:14px;color:var(--muted);margin-top:12px">Win64 only. Spout.dll is delay-loaded and staged as a runtime dependency.</p></div>

    <div class="grid grid-2 reveal" style="margin-top:24px">
      <div class="panel"><h3 class="block-title" style="margin-top:0">Third-party attribution</h3>
        <ul class="lead-list" style="margin:0">
          <li>Spout: <a href="http://spout.zeal.co/" target="_blank" rel="noopener">spout.zeal.co</a> (the Spout2 SDK, BSD 2-Clause, in THIRD_PARTY_NOTICES.md)</li>
          <li>Based on the original repository by zuyi53: <a href="https://github.com/zuyi53/Spout-UE5" target="_blank" rel="noopener">github.com/zuyi53/Spout-UE5</a></li>
          <li>Source: <a href="https://github.com/kessoning/Spout-UE5" target="_blank" rel="noopener">github.com/kessoning/Spout-UE5</a></li>
        </ul>
      </div>
      <div class="panel"><h3 class="block-title" style="margin-top:0">License</h3>
        <p style="font-size:14px;margin:0"><strong>MIT License.</strong> Use, modification and redistribution, including commercial redistribution, are permitted. Every copy must keep the copyright and license notices in LICENSE, and redistributions of the Spout SDK must keep its BSD notice. Crediting this project is appreciated but not required.</p>
      </div>
    </div>

    <h3 class="block-title reveal">Glossary</h3>
    <div class="reveal panel">
      ${SPOUT.glossary.map(g => `<div class="gloss-item"><div class="gloss-term">${g[0]}</div><div class="gloss-def">${g[1]}</div></div>`).join("")}
    </div>

    <h3 class="block-title reveal">Figure index</h3>
    <div class="reveal tbl-wrap">
      <table class="data">
        <thead><tr><th>Figure</th><th>File</th><th>Shows</th></tr></thead>
        <tbody>${Object.keys(SPOUT.figures).map(id => { const f=SPOUT.figures[id]; return `<tr><td><code>${id}</code></td><td class="mono" style="font-size:12px">${f.file}</td><td>${f.title}${f.optional?' <span class="req-tag maybe">optional</span>':''}</td></tr>`; }).join("")}</tbody>
      </table>
    </div>

    <div class="foot">
      <div>SpoutPlugin documentation &mdash; v${SPOUT.facts.version} &middot; <span class="mono">${SPOUT.facts.date}</span><br><span style="color:var(--faint)">${SPOUT.facts.module} &middot; ${SPOUT.facts.platform} &middot; ${SPOUT.facts.engine}</span></div>
      <div class="mono">From the plugin's documentation pages and user manual.<br>No screenshots or asset names invented.</div>
    </div>
  `));

  return out.join("\n");
};
