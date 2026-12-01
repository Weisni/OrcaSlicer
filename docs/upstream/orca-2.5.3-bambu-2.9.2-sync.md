# OrcaSlicer 2.5.3 and Bambu Studio 2.9.2 sync audit

Audit date: 2026-12-01

This report pins the release inputs and records the intended disposition of
each release area before integration. It is the evidence source for the pull
request; implementation and validation results will be added to the same file
instead of being inferred from a clean merge.

## Pinned inputs

| Project | Release / ref | Commit | Published | Role |
| --- | --- | --- | --- | --- |
| QuackSlicer | `v2.5.26`, `origin/main` | `5164dc11f6a30a8db73f8b0c9f7b17567beece51` | 2026-11-11 | Integration base |
| OrcaSlicer | `v2.5.0` | `40ecc66f78ed72dc368e0c1ebe40d77f00cc8a19` | 2026-11-07 | First official stable after the integrated Beta |
| OrcaSlicer | `v2.5.1` | `eef7710cb102fdb51a9bcdbd9efd61047f44774a` | 2026-11-14 | Stable maintenance release |
| OrcaSlicer | `v2.5.2` | `f92a7c065c5718b8ef1baac1cd704df2911238f4` | 2026-11-21 | Stable maintenance release |
| OrcaSlicer | `v2.5.3` | `40c05129f566f3aef354ef4f9a6b3761fc678365` | 2026-11-28 | Integration target |
| Bambu Studio | `v02.09.01.70` | `56a57d00a591360cf41bf21383915ee5bf357be5` | 2026-11-03 | Comparison baseline |
| Bambu Studio | `v02.09.02.62` | `23a33758933e712c6041e1f8f135f7d6b50004aa` | 2026-11-24 | Comparison target |
| OrcaSlicer | `main` | `528f6c8f1a4ff949ca3cce6e7f9da8606f299edd` | 2026-12-01 audit snapshot | Unreleased candidate review only |

The audit found no open QuackSlicer pull request that had to be handled before
this integration. The common ancestor of QuackSlicer and OrcaSlicer 2.5.3 is
the previously integrated OrcaSlicer 2.5.0 Beta. From that base there are 135
Quack-only commits and 293 Orca-only commits. Orca changed 1,111 paths, Quack
changed 483 paths, and 86 paths are shared. A no-write merge simulation found
17 conflict paths:

- `.github/workflows/build_all.yml`
- `.github/workflows/build_orca.yml`
- `.github/workflows/pr-label-bot.yml`
- `CMakeLists.txt`
- `README.md`
- `deps/wxWidgets/wxWidgets.cmake`
- `src/libslic3r/Format/bbs_3mf.cpp`
- `src/libslic3r/GCode.cpp`
- `src/libslic3r/Preset.cpp`
- `src/libslic3r/Print.cpp`
- `src/slic3r/GUI/GUI_App.cpp`
- `src/slic3r/GUI/Plater.cpp`
- `src/slic3r/GUI/PresetComboBoxes.cpp`
- `src/slic3r/GUI/Tab.cpp`
- `tests/fff_print/test_gcodewriter.cpp`
- `tests/slic3rutils/test_config_value_formatter.cpp`
- `version.inc`

Every shared path remains subject to semantic review even when Git merges it
without a conflict. The merge must preserve Quack branding, update and
credential namespaces, Home Assistant lifecycle/accounting, physical-roll
identity, Wave Overhangs, projected color penetration, standard-3MF handling,
support-interface corrections and all disabled-option behavior.

## OrcaSlicer stable release matrix

`merged` means the complete tagged tree is in scope for the merge. It does not
claim that runtime or physical-printer validation has already passed.

| Release | Official release area | Disposition | Quack review focus |
| --- | --- | --- | --- |
| 2.5.0 | Final plugin-permission UI and Speed Dial interaction improvements | `merged` | Keep Quack namespaces and treat plugin permissions as guardrails, not a sandbox. |
| 2.5.0 | Slicing fixes for bridges, scarf seams, Spiral Inset/gap fill, Gyroid/TPMS, wipe inward and object order | `merged` | Re-run enabled and disabled Quack slicing-option regressions. |
| 2.5.0 | Belt, prime-tower, multi-tool and preset/project fixes | `merged` | Preserve Quack material-index to physical-roll expansion and settlement authority. |
| 2.5.0 | Crash, connectivity, plugin, platform, profile and localization fixes | `merged` | Preserve Quack updater, signing and release workflows rather than upstream branding. |
| 2.5.1 | Per-nozzle toolchanger copy, Reload shortcut and updated connection guide | `merged` | Confirm nozzle-context changes do not replace Quack roll/profile selections. |
| 2.5.1 | AMF, plugin-package and Bambu LAN CA security corrections | `merged` | Retain secure Quack credential identity and certificate boundaries. |
| 2.5.1 | Object-copy, height-range, Spiral Vase, multiline-infill and plugin-pipeline slicing fixes | `merged` | Compare G-code regressions and keep custom options neutral when disabled. |
| 2.5.1 | Prime-tower, CLI, GUI, connectivity and profile corrections | `merged` | Reconcile shared `Print`, `GCode`, `Preset`, `Plater` and 3MF paths semantically. |
| 2.5.2 | Per-filament Type 1 prime volume | `merged` | Keep real-source allocation for virtual mixtures and avoid double counting. |
| 2.5.2 | Crash protection for older projects, empty first layers, OpenGL and missing nozzles | `merged` | Verify old Quack projects, profiles and migrations remain readable. |
| 2.5.2 | Top-surface, fine-resolution, tree-support, skirt, flow-test and first-layer-time fixes | `merged` | Re-run support-interface and Wave Overhang regressions. |
| 2.5.2 | STEP, arrange, tools, plugin, platform, source-build and device fixes | `merged` | Windows x64 is the local build gate; hosted CI covers the other supported lanes. |
| 2.5.3 | Flashforge Creator 5 flow calibration | `merged` | No Quack-specific overlap expected. |
| 2.5.3 | Calibration, selection, adaptive-layer and staggered-seam crash/hang fixes | `merged` | Targeted tests plus complete native registrations. |
| 2.5.3 | G-code, wipe-tower, arc-estimate, overhang, vase and 0.2 mm nozzle fixes | `merged` | Inspect accounting estimates versus measured consumption and never turn unknown into zero. |
| 2.5.3 | UI, compatible-printer, sliced-3MF, plugin and connectivity fixes | `merged` | Preserve project edits, grouped standard-3MF assignments and HA observer identity. |
| 2.5.3 | New and corrected printer/filament profiles plus complete localization | `merged` | Validate profile inheritance and recurring glossary terminology. |

The two user-visible OrcaSlicer 2.5.0 compatibility changes are retained: Bambu
process presets that inherit the upstream default use Grid sparse infill, and a
feature filament left on Default resolves to the object's filament. Existing
Quack project values and explicit settings remain authoritative.

## Bambu Studio 2.9.1 and 2.9.2 matrix

Bambu Studio is not merged as a tree. Its history and vendor integrations have
diverged substantially from OrcaSlicer; only small, independently reviewed
fixes that are absent from OrcaSlicer are eligible for a focused port.

| Release | Bambu release area | Disposition | Reason / follow-up |
| --- | --- | --- | --- |
| 2.9.1 | H3C and mixed-nozzle-diameter printing | `separate_candidate` | The mode spans at least 58 files and Bambu documents support/wipe-tower estimate limitations. It needs a dedicated Quack design for stock, purge and HA accounting. |
| 2.9.1 | Color mixing | `existing_equivalent` | OrcaSlicer 2.5 already supplies the color-mixing implementation included by the tagged merge. |
| 2.9.1 | Initial-layer wall/infill width, sub-top pattern, Archimedean ironing and alternating-layer conformal fill | `separate_candidate` | Useful slicing controls, but each requires behavior and compatibility tests rather than a release-tree copy. |
| 2.9.1 | Tree-support tip diameter | `existing_equivalent` | Quack/Orca already contain `tree_support_tip_diameter`. |
| 2.9.2 | P3C support and vendor cloud/device changes | `vendor_specific_not_ported` | Hardware- and Bambu-service-specific code is not required for QuackSlicer parity. |
| 2.9.2 | H2D mixed-nozzle-diameter expansion | `separate_candidate` | Same accounting and known-estimate constraints as the 2.9.1 multi-diameter mode. |
| 2.9.2 | Decimal infill density and cross-part color penetration | `separate_candidate` | Potentially useful, but cross-part behavior must not silently alter Quack's existing `color_penetration_mode`, including `projected`. |
| 2.9.2 | Split selected parts, per-move nozzle/filament preview and per-filament time | `existing_equivalent` | The tagged Orca/Quack tree already has split-to-object behavior and filament-time/toolpath infrastructure; GUI equivalence is reviewed after the merge. |
| 2.9.2 | Binary STL files with zero normals misdetected as ASCII (Bambu PR 12963) | `existing_equivalent` | Orca 2.5.3 already checks header facet count against file size in `deps_src/admesh/stlinit.cpp`; `tests/libslic3r/test_stl.cpp` covers an all-ASCII-range binary STL. |
| 2.9.2 | STEP import initialization hang (Bambu PR 13103) | `existing_equivalent` | Orca 2.5.3 initializes `Step::m_stop_mesh` to false and resets it after a joined mesh task. |
| 2.9.2 | Shared-layer instance placement (Bambu PR 12861) | `existing_equivalent` | Orca's stable line contains its own object-instance slicing correction; verify with targeted tests after merge. |
| 2.9.2 | All-instance conflict checking (Bambu PR 12863) | `existing_equivalent` | Quack/Orca already iterate every instance and count total instances. |
| 2.9.2 | Null-safe system certificate lookup (Bambu PR 12925) | `existing_equivalent` | Quack/Orca already guard missing environment variables on every platform. |
| 2.9.2 | Tree-support hang in mixed-diameter mode (Bambu PR 13060) | `vendor_specific_not_ported` | The affected Bambu mode is not being ported in this maintenance sync. |
| 2.9.2 | CLI backup-thread shutdown hang (Bambu PR 12875) | `ported` | The Windows-only static destructor now avoids waiting on a mutex held by a worker already terminated by `ExitProcess`; other platforms retain the normal join. |
| 2.9.2 | wxGTK multiline-field use-after-free (Bambu PR 13063) | `ported` | A GTK-only `wxTextCtrl` subclass refreshes the text-layout cache after Freeze/Thaw buffer swaps; Windows and macOS keep the original control. |
| 2.9.2 | Other focused crash fixes | `separate_candidate` | No further generic gap was identified in the reviewed release-note set. |
| 2.9.2 | Remaining UI, device, profile and Bambu-service fixes | `vendor_specific_not_ported` | Either already covered by Orca's independent implementation or tied to Bambu-only products/services. |

## Unreleased OrcaSlicer main candidates

The official 2.5.3 tag and current `main` have diverged since their common
ancestor, so a raw tag-to-main commit count is not a release delta. The
following post-release-date clusters were reviewed at the pinned `main` commit.
They are deliberately not part of this stable-release sync and require an
explicit decision before a separately tested integration:

| Candidate | Representative commits | Assessment |
| --- | --- | --- |
| G-code positioning, fan-marker, Hilbert retraction and multi-plate prime-tower corrections | `021c6d6e22`, `5f6f61c179`, `51cfff89c6`, `f564ce39c4`, `7ad819a2fa` | High-value correctness work. Likely stable as a cluster, but it intersects Quack preheat, dispatch and accounting paths and should be backported together with its tests. |
| Tree/normal support expansion and regeneration corrections | `122a46c9d7`, `1c4f5a515b`, `3b9face0f6`, `5abe532d67`, `0895cd8048` | Relevant to Quack's support-interface fixes. Integrate only after output comparisons for normal and organic supports. |
| Mirrored-part paint, boolean, split-modifier and scaled-paste preservation | `7aa23c6928`, `2aeb1488bd`, `ae92e7d071`, `f157d89350`, `cafe08aa1b` | Useful project-editing preservation with a moderate 3MF/undo regression surface. A focused backport is preferable to following `main`. |
| Assembly View improvements and customizable Prepare toolbar/gizmo bar | `2f251bc9d8`, `eb790b0a09` | Interesting user-facing features, but larger GUI changes and not maintenance fixes. Candidate for a dedicated feature PR after cross-platform layout review. |
| Large-STL, UTF-16 app-path and shutdown/crash guards | `e557ef6a71`, `8da14859ac`, `5cdf5bf8fa`, `039b8c4ed9` | Small, important platform fixes. Good candidates for an early focused maintenance backport if no 2.5.4 release supersedes them. |

The default recommendation is to wait briefly for the next official Orca
maintenance release. If an early backport is requested, start with the platform
guards and G-code correctness cluster, not the larger GUI features.

## Validation and release boundary

The local Windows build must use capped parallelism so it does not saturate the
computer. Source, unit and package checks cannot establish printer safety,
physical fit, print quality, cloud acceptance or live Home Assistant behavior.
Those remain explicit external gates. This sync requires review because it
touches shared slicing, project, GUI and build paths; it is therefore not
eligible for unattended merge or release publication.

## Merge and compromise record

The complete OrcaSlicer 2.5.3 tag is retained as the second parent of merge
commit `d94db6ccda037993b84b07c3e4bbb5f8248b7cb0`. Sixteen conflicts occurred in
the real merge; the predicted `build_orca.yml` conflict merged automatically.
All 86 shared paths were enumerated after resolution and scanned for removed
Quack contract symbols. The only matching removal was a local variable replaced
by Orca's slot-name binding; HA isolation remains in the same path.

Important conflict compromises are:

- Orca's lifted-travel safety keeps the nozzle raised over detours while every
  emitted segment still honors Quack's optional Wave Overhang travel speed.
- Orca's wipe-tower collision check now includes only a tower that will really
  print, while Quack's per-object prime towers remain excluded from the single
  static-tower path.
- Orca's project-compatible-printer preservation is applied after Quack verifies
  an HA-managed filament against its saved baseline, so neither rule overwrites
  the other.
- Orca's preserved paint/filament assignments on a printer switch are combined
  with Quack's previous-printer-aware HA/profile selection update.
- Shared 3MF mesh offsets now follow component rotation and scale, while Quack's
  grouped standard-3MF material dialog and relative-position preservation stay
  authoritative.
- Quack's release workflow, README, executable names, installer associations,
  upgrade GUID and version namespace remain fork-specific. Orca's optional KMS
  signing hook is retained but activates only when its explicit environment key
  exists.
