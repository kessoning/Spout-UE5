# Release readiness

This page ships inside the 2.0.0 release archives. It describes what qualification of a release
consists of and what it does not cover. Do not treat historical releases or successful compilation
as approval of changed source.

## Release 2.0.0

2.0.0 is the stable release of 2.0. Its plugin code, shaders and content are those of 2.0.0-rc.2; the version and the
documentation changed. It was checked as follows, on one desktop (NVIDIA GeForce RTX 4090, Windows 11), on every
declared engine (UE 5.3 through 5.9):

- The complete automation suite, built with the test marker: 226 tests, all passed on every engine.
- The release archives, built for every engine and audited; the shipped binaries loaded in an editor; and a test project
  built, played and packaged (Development and Shipping) from each archive, with both packaged games run.
- The Fab edition of every engine:
  - built with BuildPlugin and the compiler that Epic publishes for that engine's build farm (MSVC 14.34 for UE 5.3, 14.38
    for UE 5.4 to 5.6, 14.44 for UE 5.7 and 5.8). None is published for UE 5.9, which was built with MSVC 14.44;
  - every source file compiled against the Windows SDK headers that match those engines, and on UE 5.8 and 5.9 also with
    MSVC 14.50;
  - the build output installed into the engine's own plugin folder, as the launcher does, and used from a Blueprint-only
    project (UE 5.3 through 5.9) and a C++ project (UE 5.3 and 5.9): editor, Play, and packaged Development and Shipping
    games. On UE 5.3 and 5.4 a script cannot start Play in a Blueprint-only project, so Play was checked there only in
    the C++ project on UE 5.3;
  - every asset loaded and every Blueprint compiled.

Not repeated for 2.0.0, so the results below stand for the code it did not change: the comparisons with 1.1.0 and
2.0.0-rc.1, the long runs, projects saved with 1.1.0, editor-time sending and the Spout demo applications. Not
covered: other GPU vendors and multi-GPU machines, TouchDesigner, Resolume and other applications, driver resets, and
Fab's own build and scan.

## Release 2.0.0-rc.2

2.0.0-rc.2 is the second release candidate for 2.0. Compared with 2.0.0-rc.1 it changes one thing: with two or more
render-target or camera senders, the frames sent while a world ticks are handed to the GPU together right after that
tick, instead of one by one. No setting, asset, Blueprint node or public function changed. The measured effect is in the
changelog.

The change was checked as follows, on one desktop (NVIDIA GeForce RTX 4090, Windows 11):

- The complete automation suite, built with the test marker, on UE 5.3 through 5.9: 226 tests, all passed on every
  engine. Seven are new; with parts of the change removed on purpose, exactly the tests for those parts fail.
- Alternating runs against 2.0.0-rc.1 in packaged UE 5.8 Shipping test games, received by an independent native test
  receiver: one to ten cameras, sizes up to 3840x2160, several frame rates, a slow receiver and a second program
  drawing on the GPU. No scenario is slower.
- The received images compared with 2.0.0-rc.1, 922 random starts and stops of senders, and 30 minutes with ten camera
  senders while other programs used the machine: no wrong image, no plugin warning and stable memory.
- Before publication: the release archives built for every engine and audited, and a test project built, played and
  packaged (Development and Shipping) from each ZIP on UE 5.3 through 5.9.

Not repeated for 2.0.0-rc.2, so the 2.0.0-rc.1 results below stand for the code it did not change: the Fab edition, projects
saved with 1.1.0, editor-time sending by hand, the comparison with 1.1.0, the 30-minute runs on an idle machine and
the Spout demo applications. Not covered: other GPU vendors and multi-GPU machines, TouchDesigner, Resolume and other
applications, and driver resets.

## Release 2.0.0-rc.1

2.0.0-rc.1 is the first release candidate for 2.0, the first release after 1.1.0. It was published for testing before 2.0
is declared stable. Compared with 1.1.0 it adds:

- **Output options for senders** (Alpha, Publish As, Color, Output Size, Flip Vertically, Max Frame Rate) on the
  Spout Sender actor, the Spout Sender With Options node and the camera component. With every option at its default
  no extra work runs and the frame is published as in 1.1.0; any other value adds one GPU pass per published frame.
- **Camera sender:** Send From Camera on the Spout Sender actor and the Spout Camera Sender component; **Paused**;
  **Alpha on receive** (Use, Ignore, Invert).
- **Frame data, camera data and frame sync**, compatible with the Spout SDK's memory buffer and its `SetFrameSync` /
  `WaitFrameSync`.
- **Media Framework:** the Spout Media Source and Spout Media Output assets in the new SpoutMedia module.
- **Async Receive for 10-bit and 16-bit float senders.**
- **Behaviour change:** a Spout Sender placed from now on starts with Alpha Auto (opaque for viewport and camera
  sources). Saved actors, Blueprint subclasses, spawn templates and the Blueprint nodes keep what they had.

It removes the D3D11-on-12 fallback path, the development switches that 1.1.0 documented as diagnostic only and the
experimental new-frame wait of the synchronous receive, and it moves the example content into `Examples` and
`Materials` folders with core redirects. The README's "Moving from 1.x" section lists what a project may need to change.

The changes were checked as follows, on one laptop (NVIDIA GeForce RTX 5080 Laptop GPU, Windows 11):

- **During development:**
  - The complete automation suite, built with the test marker, after each group of changes: 205 tests on UE 5.3,
    5.8 and 5.9 with the Media Framework assets, 216 with the content move on the same three engines, 217 on UE 5.8
    with the background preparation of frame-count objects. Every test passed each time.
  - New tests cover the output options against the texels received back, Alpha on receive, the camera sources, frame
    data, camera data and frame sync against the Spout SDK's buffer layout and event names, the Media Source and Media Output, Async Receive of 10-bit and
    16-bit float senders, the plugin's lock order and thread ownership, and projects saved with 1.x loading the moved
    content.
  - A performance audit of 2.0 against the source before it, in packaged UE 5.8 Development test games with traced
    runs. The one change it led to (frame-count objects prepared in the background, so the first streams no longer
    stall a frame) was compared with the source before it, alternating runs, and showed no difference in steady state.
  - Independent reviews of the changes; their findings were fixed and tested.
- **Before publication** (the release gate): the automation suite on UE 5.3 through 5.9 on the final source; the
  release archives built for every engine and audited; the Fab edition built for every engine, compiled with the
  compiler and checked against the Windows SDK headers that Fab's build farm publishes for that engine, and installed
  the way the launcher installs a Fab plugin; projects saved with 1.1.0 opened and run on 2.0.0-rc.1; a test project
  built from each release ZIP and each Fab package (UE 5.3 through 5.9); the shipped-binary check; editor-time sending
  in the level editor, with Play started and stopped while it runs; a performance comparison with 1.1.0 in packaged
  UE 5.8 test games; 30-minute runs of four streams and of streams closed and reopened; and the Spout 2.007 demo
  sender and receiver.

Not covered for 2.0.0-rc.1: other GPU vendors and multi-GPU machines, the RTX 2060 laptop used for earlier
measurements, TouchDesigner, Resolume and other applications beyond the Spout demo applications, driver resets, and
Fab's own build and scan.

## Release 1.1.0

1.1.0 adds, compared with 1.0.1:

- **Editor workflow:** a Project Settings page (Plugins > Spout); Send In Editor and Receive In Editor on the actors,
  which stream while the level is edited when the Startup Policy is Editor and Play; List Spout Senders, a pure Get
  Max Spout Senders and a sender dropdown that shows size and format; Get Spout Receiver Session Info, with two newly
  reported refusals (the per-stream limit and a sender on another graphics card).
- **Behaviour changes:** ending Play In Editor closes only the streams that Play session's world used; the example
  Blueprints connect to each other by default and the receiver example shows the stream unlit, with an optional output
  render target; Shipping builds no longer register the development switches, and the retired `r.Spout.AsyncReceive`
  is removed.
- **Performance changes:** the D3D11-on-12 device is created only for the path that uses it; a receiver no longer
  reserves budget for a CPU readback it does not use; asynchronous senders' owed frames are resolved together at the
  end of a render-command flush; a viewport source's textures are released with its last sender.
- **Spout SDK 2.007.018**, the official binaries (hashes in the third-party notices).

No Blueprint node, actor setting or asset was removed or renamed, and the defaults keep every stream to Play. The
changes were checked as follows, on one desktop (NVIDIA GeForce RTX 4090 for Unreal, an Intel UHD 770 driving the
display, Windows 11):

- **During development:**
  - The complete automation suite, built with the test marker, on every declared engine (UE 5.3 through 5.9) after
    each group of changes: 184, 197, 198, 199 and 203 tests, all passed on every engine.
  - New tests cover the per-world closing, the settings page, editor streams and their pause without a Realtime
    viewport, the sender list, every refusal reason, the examples connecting with their defaults, and the performance
    changes.
  - BuildPlugin on every declared engine with no plugin warnings.
  - A sender on the Intel GPU received by Unreal on the RTX 4090: refused with one warning naming both GPUs, on every
    engine.
  - The packaged test game (Development, UE 5.3 and 5.8) after the performance changes.
  - A review of the editor workflow in the level editor on UE 5.8; its findings were fixed and tested.
- **Performance changes:** each was compared with the same build with that change switched off, in alternating runs,
  in a packaged UE 5.8 Development test game (60 seconds per run, two passes, the machine otherwise idle). The
  measured differences are in [limitations](LIMITATIONS.md#performance-changes-in-110). A change that showed no gain
  was left out.
- **Before publication** (the release gate): the automation suite on UE 5.3 through 5.9 on the final source; the
  release archives built for every engine and audited; a build without the test marker on UE 5.3 and 5.9; projects
  saved with 1.0.x (placed actors, the example Blueprints, a C++ caller) opened and run unchanged; a test project built
  from each release ZIP (UE 5.3 through 5.9) and from the Fab edition; the shipped-binary check; a compile against the
  older Windows SDK headers that Fab's UE 5.3 builder uses; editor-time sending in the level editor, with Play started
  and stopped while it runs; then 1.0.1 and 1.1.0 measured alternately on UE 5.8, and a final manual look.

The soaks and the laptop measurements of 1.0.0 were not repeated; their results below stand for the code 1.1.0 did
not change. The engines are those described for 1.0.1 and 1.0.0 below.

**Source changes after the release.** Two changes were made to the source after the 1.1.0 archives were built (the
changelog lists them under "Updated after the release"): a paused editor stream names its cause, and the editor
module compiles with MSVC 14.34 and 14.35. The archives for UE 5.6 to 5.9 were rebuilt with them on 2026-11-30 and
replace the first ones; precompiled 1.1.0 archives for UE 5.3, 5.4 and 5.5 are no longer published. The changes were
checked on one laptop (NVIDIA GeForce RTX 5080 Laptop GPU, Windows 11) with UE 5.6, 5.7, 5.8 and 5.9:

- The complete automation suite, built with the test marker: 203 tests, all passed on each of the four engines. One
  test is new and one is extended for the pause message.
- BuildPlugin on the four engines, with and without unity files and precompiled headers: no warning or error.
- Every translation unit of those builds compiled again with MSVC 14.38 (UE 5.6) and MSVC 14.50 (UE 5.7 and 5.8)
  against the Windows SDK 10.0.22621 headers: no error or warning.
- The editor module's file compiled with MSVC 14.34 and 14.35 on UE 5.6, beside the file as released: the released
  file gives error C3779 twice, the changed file does not. UE 5.6 itself refuses these two compilers, so a complete
  build with them was not made.
- In a UE 5.8 editor that never had the focus: with Unreal's default settings the Spout actors' Status names Use
  Less CPU when in Background and the log says it once; with that setting off they stream, and with Realtime off
  their Status names Realtime.

Before the rebuilt archives are published: the release script's audit of each archive, and a test project built from
each archive, with Play and with Development and Shipping packages run.

Not checked for these two changes: UE 5.3, 5.4 and 5.5, and Realtime switched off in a focused editor that then goes
to the background, which only the automation test covers.

## Release 1.0.1

1.0.1 changes, compared with 1.0.0: a sender fix (a Game Viewport Only name that had been sending alone kept being
refused once a second name started), UE 5.9 support, the Async Receive fallback for 10-bit and float senders logged
as information instead of a warning (with the receiver actor's Applied Settings showing the receive path in use), the
automation tests and the build-input digest compiled only in test builds, and comment and documentation updates. The
transfer paths, the defaults and the public API are unchanged. The changes were checked as follows, on one desktop
(NVIDIA GeForce RTX 4090, Windows 11):

- the complete automation suite, 177 tests including a new one for the sender fix, on every declared engine (UE 5.3
  through 5.9), built from the release source with the test marker: all passed on every engine;
- the new sender test on UE 5.8 against the same source without the fix: it fails there (the first name refused three
  times and one frame published instead of four), so the test detects the defect;
- the release archives are built by BuildPlugin without the test marker and pass the pipeline's archive checks, as
  for 1.0.0.

The packaged-host matrix, the performance runs and the soaks were not repeated for 1.0.1; their 1.0.0 results below
stand for the code 1.0.1 did not change. UE 5.9 is UE 5.9.0 (changelist 60351404), an installed build without local
changes; the other engines are those described for 1.0.0 below.

## Final release additions (1.0.0)

The final 1.0.0 release adds, to the qualified release-candidate code described under "Automated qualification of
the release candidate" below: Game Viewport Only (now the default of the Spout Sender node), the drag-and-drop
Spout Sender and Spout Receiver actors with an editor-only module for the Place Actors panel, and internal
receiver-session bookkeeping the actors use. These additions were checked in proportion to the change, not with
the full qualification below:

- on UE 5.8, in Play In Editor embedded in the level editor: Game Viewport Only (exact rectangle, colours, HUD and
  UMG, resize, Play stop and restart); the actors (placement registration, default settings, discovery and
  reconnection, aspect ratio, output render target, shared ownership with other actors and Blueprint callers,
  shared settings, Play stop and restart); the receiver's session membership and reopen after a Blueprint Close
  Receiver; and a manual review including placement from the Place Actors panel;
- on every declared engine (UE 5.3 through 5.8): BuildPlugin and archive checks; the actors' automation tests
  (placement registration, default settings including Async Receive on, session membership and identity, and the
  ownership rules); and a packaged Development game that loads `Spout.dll` from the package, sends Game Viewport
  Only through a Spout Sender actor and receives an external Spout sender with a Spout Receiver actor (exact
  pixels, disable and enable, a Blueprint Close Receiver and reopen, a refused consumer beside a shared session,
  and a clean exit and restart).

Those runtime checks ran on binaries built from the same code before the release's version and documentation
were finalised. The published archives were then rebuilt from the final source, whose code is the same apart from
comments; they were not run again.

**Engines used for the final archives** (one desktop, NVIDIA GeForce RTX 4090, Windows 11): UE 5.6, 5.7 and 5.8 are
standard installs. UE 5.4 and 5.5 are installs with local changes (two edited engine header lines each and a locally
rebuilt UnrealBuildTool), as for the candidate. UE 5.3 is UE 5.3.2 with one engine header line changed locally (the
AddressSanitizer `__has_feature` guard in `ConcurrentLinearAllocator.h`) and a locally rebuilt UnrealBuildTool,
compiling with MSVC 14.44. The final UE 5.3 archive was not run on an unmodified UE 5.3.2. Its prebuilt binaries
carry Epic's UE 5.3.2 module build ID (27405482), the one an unmodified UE 5.3.2 editor expects. The candidate's UE
5.3 archive, an earlier build, was also checked on an unmodified UE 5.3.2 with MSVC 14.36; that result is not
carried over to the final archive. An unmodified UE 5.3.2 does not compile its own headers with MSVC 14.44
(warning C4668 on `__has_feature`), with or without this plugin.

The candidate results below stand for the code the final release did not change. They are not a qualification of
the additions.

## Automated qualification of the release candidate

For the 1.0.0 release candidate the release pipeline:

- builds the plugin with BuildPlugin for every declared engine (UE 5.3 through 5.8) from the
  release source (a commit, or a recorded base commit plus exact patch) and validates each
  archive's layout, descriptor, `Spout.dll` hash, precompiled data, licensing files and shipped
  document links;
- runs the plugin automation suite, and Development and Shipping packaged hosts with repeated
  launches, on every declared engine from that source;
- installs the exact UE 5.3 and UE 5.8 archives into fresh host projects and repeats automation and
  Development/Shipping packaged checks from them. Those checks load `Spout.dll` from the packaged
  game, run the shipped Blueprint examples and their EndPlay cleanup, restart same-name streams,
  travel between levels, compare pixels in both directions with an independent native Spout
  process, and receive a 10-bit stream with Color Space sRGB, checking every decoded value against
  the exact sRGB function;
- measures a packaged UE 5.8 Development host built from the exact UE 5.8 archive at a 60 Hz work
  rate on one development laptop (NVIDIA GeForce RTX 2060 laptop GPU, Intel Core i7-10750H,
  Windows 11): 1080p and 4K send and receive, four simultaneous 1080p streams, CPU receive
  fallback, an idle receiver, resize churn and the paced close/reopen workload below. A scenario
  passes only when at least 90% of publication opportunities and of the 60 Hz target are observed
  with zero corrupt pixels;
- runs the 30-minute release test (at least 30 minutes) on the same laptop, on a packaged UE 5.8
  Development build made from the exact UE 5.8 archive: a 1080p 60 fps BGRA8 stream in each
  direction, consumed by external Spout processes, judged against acceptance criteria that are fixed
  before the run. The release test's scene does not reach 60 fps on that laptop at its default
  (Epic) quality, even with no Spout activity. The release test therefore runs at the highest
  standard Unreal scalability level at which the scene alone meets the release test's frame-pacing
  limits; that level is chosen by measurement and fixed before the run. The render-target send is
  asynchronous by default, so the release test's send-access criteria judge frames abandoned for
  access, not failed access attempts, and every frame must still be published or counted from the
  send's per-frame outcome log; the original attempt counts are reported beside them. The receive is
  Async Receive by default: for a receive shown by its log to have run on the worker from start to
  end, the receive-contention ratio of failed access attempts to publications is reported, not
  gated, because the worker counts every failed poll; delivery, freeze, recovery and every other
  criterion apply unchanged, and a synchronous receive is judged by the original criteria. The
  continuity limits are: no 10-second window below 90 %, at most 3 frames missed in a row, no
  freeze, and a new frame within 3 frames after a missed one. The release test's result belongs to
  one set of binaries. For 1.0.0 the release test ran once on this release's binaries and met every
  criterion but one: one 10-second window of 183 showed 89.8 % of the sender's frames. Whole-run
  delivery was 98.4 %, at most 2 frames were missed in a row, there was no freeze, and a new frame
  followed every missed one within 3 frames. 1.0.0 ships with that result as a known limitation: the
  run is not counted as a pass, and the result is not established for other workloads or hardware.
  An earlier 1.0.0 build also ran the release test once. Its result belongs to that build only; it
  does not carry over to changed binaries. Both runs' measured results and what they look like on
  screen are in [limitations](LIMITATIONS.md#async-receive-the-default);
- measures the same scene at its default quality with no Spout activity, with one stream sent,
  with one received, and with both. This shows the plugin's cost in a scene that keeps the GPU busy
  (see [limitations](LIMITATIONS.md)). It is a measurement, not a gate. The asynchronous
  render-target send's own extra GPU time was not established on the laptop; 1.0.0 ships with
  that result as a known limitation, not as a measurement that passed.

The measurements include a serialized pixel observer and queue drain. They are not a claim about
other hardware, other scenes, isolated plugin cost or unobserved asynchronous throughput.

## Close and reopen

The qualified close/reopen workload is specific: one 1080p BGRA8 sender and receiver in one packaged
process, both closed and reopened every two seconds through the Blueprint nodes, with the caller
clearing its references at close, at the default `r.Spout.MaxRetainedMiB` and Unreal's default
garbage-collection interval, for 60 and 180 seconds. It is not a general safe restart rate.

Closed receiver outputs stay reserved until Unreal collects them, so budget pressure depends on
garbage-collection timing, resolution, format, concurrent streams and caller-held textures. On an
RTX 4090 development desktop, closing and reopening one 1080p stream twice per second exhausted the
default budget after about 20 seconds, and new receiver outputs were then refused until the next
collection; the same case passed with a 4 GiB diagnostic budget, which is a comparison, not a
changed default. That stress case stays in the pipeline and fails its delivery gate at the default
budget on the laptop too; it is not supported at that budget. A receiver that stays open while its
sender restarts is unaffected. See
[limitations](LIMITATIONS.md) for the retention contract and the options available to an application.

## Not covered by automated qualification

External product interoperability (for example TouchDesigner, Resolume or OBS), GPU vendors other
than NVIDIA, multi-GPU machines, driver resets and device loss, engine-level
(`Engine/Plugins/Marketplace`) installation and manual editor use require target-system
qualification. Success against the native test peer does not establish those claims. A final
manual acceptance test is run on the exact release archives before publication.

The supported packaging workflow uses Visual Studio with the C++ workload and a supported Windows
SDK; packaging without a compiler is not a supported configuration. With the plugin in a
Blueprint-only project's `Plugins/` folder, a UE 5.8 package built during release testing did not
contain the plugin; adding a C++ class to the project is the verified workaround.

The descriptor sets `IsBetaVersion` to false; that metadata does not certify production readiness
for a particular deployment. Qualify the exact archive with your engine build, GPU, driver, external
application and expected long-running workload before deployment. Public behavior is documented in
[limitations](LIMITATIONS.md) and [Blueprint API](BLUEPRINT_API.md).
