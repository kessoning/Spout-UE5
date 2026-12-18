# Spout 2.0-rc: handoff for another machine

Internal working note (2026-12-18). Not user documentation and never shipped: `build.ps1` rejects `Docs/Internal/`
in release archives, and the Fab packager copies only the public documents.

## Where things stand

- **Release candidate: ready for human acceptance.** Every automated check passed on UE 5.3 to 5.9. The full record
  is in the final report (see "Material that exists only on the laptop").
- **Branch:** `dev/2.0-rc`, pushed to `origin/dev/2.0`. The packaged source is 3ad7544 (tree 484a9e9); later commits
  on the branch, this note included, change no plugin file.
- **Version:** `2.0.0-rc.1` (descriptor Version 11). Not tagged, not merged, not published. No pull request.
- **Packages:** built from 3ad7544 and verified by SHA-256, on the laptop only:
  - `Patreon`: seven Win64 ZIPs, UE 5.3 to 5.9;
  - `Fab\upload-ready`: seven Fab source packages, UE 5.3 to 5.9;
  - `Records`: audits, provenance and `SHA256-ALL.txt`.
- Nothing is running and no build lock is held for Spout.

## Decisions taken by the maintainer (2026-12-17)

- UE 5.3 stays supported.
- The Fab edition leaves out `M_SpoutMaterial` and `RT_SpoutReceiverExample`, as in 1.1.
- The Fab listing covers UE 5.3 to 5.9. The gate built every Fab package with the compiler and Windows SDK headers
  Fab's build farm uses for its engine (MSVC 14.34 and SDK 10.0.18362 on UE 5.3), so 1.1's UE 5.3 failure (C3779)
  does not apply.
- The branch was pushed to `origin/dev/2.0`.

## Waiting on the maintainer

1. Review of the judgement calls made during testing:
   - the 4K sender's render-thread timing, 0.005 ms over its limit; eight alternating reruns show 2.0 faster;
   - the load recorder that stopped during one 2.0 pass; a separate GPU watcher saw no outside load;
   - restart memory measured with nvidia-smi, because Windows' per-process counter climbs without bound on every
     version;
   - window-only screenshots for the Spout demo app check;
   - the README link found by the final build, fixed in 3ad7544.
2. The manual acceptance checklist: TouchDesigner, Resolume, the RTX 2060 laptop, a non-NVIDIA GPU, installing
   through Fab's launcher, and a real 1.1.0 project.
3. When 2.0.0-rc.1 goes to Patreon testers and to Fab.

## Open request: remove the two assets from the GitHub ZIPs

Not started. The maintainer approved this on the condition that the assets are unused, and they are not:

- **Projects saved with 1.x:** `Config/DefaultSpoutPlugin.ini` redirects `/SpoutPlugin/Content/M_SpoutMaterial` and
  `/SpoutPlugin/Content/RT_SpoutReceiverTest` to them. Removing them breaks every 1.x level or material instance that
  used them, the case the migration check opens.
- **Automation tests:**
  - `SpoutPluginColorDecodeTests.cpp` and `SpoutPluginAsyncReceiveTests.cpp` render through `M_SpoutMaterial`;
  - `SpoutPluginExamplesTests.cpp` checks both assets and their redirects.
- **The packaged host test:** `Tests/SpoutHostTest/.../SpoutHostTestPixels.cpp` loads both assets.
- **Documentation:** README, QUICK_START, RECEIVER, LIMITATIONS, the manual source and PDF, the website data, and
  the screenshot checklist. Also `Scripts/ExampleContent` (thumbnail refresh and asset commandlet).

"Unused" in the Fab audit meant only that no other asset references them. That matters for Fab's rule on unused
assets, not for GitHub users.

Recommendation: keep them in the GitHub ZIPs. If the maintainer still wants them gone, the work is:
- delete the assets and their redirects;
- adapt the three test files and the host test (use `M_SpoutDisplayUnlit` and a transient render target);
- update every document above, regenerate the manual PDF, and run `Scripts/Validate-Documentation.ps1`;
- add a CHANGELOG and UPDATES_NOTES entry that names the break for 1.x projects;
- rebuild all seven engines, repeat the automation suite on each, the archive audit, the Fab scan and the migration
  check, then repackage.

That is several hours of machine time, and the current packages are replaced.

## Continuing on another machine

- **Repository:** `git fetch origin` and `git switch dev/2.0-rc` (track `origin/dev/2.0`). Commit as the
  maintainer's configured identity, with no AI attribution and no plan or task identifiers in commits or shipped
  files. `origin` is a public repository: ask before every push. Do not merge into `main`.
- **Engines:** UE 5.3 to 5.9 installed, DirectX 12, an NVIDIA GPU for the GPU tests. UE 5.3 and 5.4 C++ builds need
  MSVC 14.38 or older (the engine headers break with 14.40 and later; see `Docs/TROUBLESHOOTING.md`).
- **Fab-matching compilers:** MSVC 14.34 for UE 5.3, 14.38 for 5.4 to 5.6, 14.44 for 5.7 to 5.9. On the laptop they
  came from an AutoSDK folder selected with `UE_SDKS_ROOT`; rebuild that folder on the new machine before any build
  meant to match Fab.
- **Release build:** `build.ps1 -FullMatrix -OutputRoot <scratch folder outside the repository>`. It builds every
  engine, validates the archives and writes a manifest. About 15 GB free space is needed.
- **Manual PDF:** `Docs/build_user_manual.py` needs reportlab.
- **Documentation check:** `Scripts/Validate-Documentation.ps1` (90/90 at 3ad7544).

## Material that exists only on the laptop

Not in git and not synchronized:
- **Work folder:** `Spout-Work`, the sibling folder of the repository. It holds:
  - the plan and decision register (`PLAN-2.0-RC.md`, decisions D-01 to D-28, latest "STATUS AT STOP" section);
  - the final report and the acceptance checklist in `Evidence\development\release-2.0.0-rc.1`;
  - the gate, performance and endurance records, and the gate scripts;
  - the Fab packager and audit tools in `Tools`;
  - the workspace rules.
- **Packages:** `SpoutBuild\2.0.0-rc.1`, about 892 MB.

To continue release work elsewhere, copy `Spout-Work\PLAN-2.0-RC.md`, `Spout-Work\Tools`, the
`release-2.0.0-rc.1` evidence folder (about 560 MB) and the package folder. Then check the packages with
`sha256sum -c` against `Records\SHA256-ALL.txt` from the package root. Documentation and source work need only the
repository.

## Follow-ups outside the release candidate

- `Scripts/Record-SpoutMachineLoad.ps1` can exit silently during a long run; make it fail loudly or restart.
- The performance scripts read Windows' per-process GPU memory counter, which is wrong for scenarios that close and
  reopen streams; read whole-GPU memory there instead.
- After any README change, run the archive link check (or a single-engine build) before packaging.
