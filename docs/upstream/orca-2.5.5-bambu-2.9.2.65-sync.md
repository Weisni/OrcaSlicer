# OrcaSlicer 2.5.5 and Bambu Studio 2.9.2.65 sync

## Inputs

| Project | Ref | Commit |
| --- | --- | --- |
| QuackSlicer | `v2.5.36` and `origin/main` | `93eca9b4c2c2e19ea06d64259772f85ed650c564` |
| OrcaSlicer | `v2.5.4` | `74449c731fb5ebcbb13dd950aa2016feef83a76c` |
| OrcaSlicer | `v2.5.5` | `3c88cf761ea11187b6b7fb48b2e0dd85ddf8a49a` |
| Bambu Studio | `v02.09.02.65` | `7aff212e8ab491fb29065973e65de5e5fe0918b8` |

QuackSlicer 2.5.36 already contains OrcaSlicer 2.5.3. The next Quack version is
2.5.37. The tagged merge adds 160 Orca commits and touches 1,511 paths. The two
branches changed 70 paths in common, including 13 textual conflicts. For the
individual fixes, see the [2.5.4 release notes](https://github.com/OrcaSlicer/OrcaSlicer/releases/tag/v2.5.4)
and the [2.5.5 release notes](https://github.com/OrcaSlicer/OrcaSlicer/releases/tag/v2.5.5).

## OrcaSlicer changes

| Area | Changes and compatibility considerations |
| --- | --- |
| App and project stability | Windows shutdown and printer-agent progress, failure to open the startup log, object-list and plate-editor lifetime, arranging, selection, return from assembly view, macOS input and dialogs, and Linux save location. |
| Presets and 3MF | Preserve invalid user files, load same-directory user inheritance, copy linked preset contents into backups, restore user filament presets and variable-length device settings by slot, and retain the saved printer of sliced 3MF files. |
| Slicing | Fix raft plus combined infill, solid infill on thin Arachne walls or at line-width/layer-height equality, separate-material bridge anchoring, and holes beside extra internal bridge layers. Fix Spiral Vase bottom shells, fuzzy-skin validation and object/modifier support speeds. |
| Support | Regenerate supports when dependent walls change, retain grid fill lines, fix bed-only support enforce areas, iron non-organic tree interfaces and restore first-layer organic tips. These fixes can change support toolpaths and print estimates. |
| Tool changes and G-code | Correct Type 1 tower positioning and approach, toolchanger purge accounting, Type 2 retraction, per-filament variant settings, disabled M73 with multiple pauses, Klipper preview state, and belt-printer second-row coordinates and infinite Y. |
| Devices and calibration | Restore Creality LAN, Moonraker print start and plate index, QIDI external spool selection, H3C status guards, Bambu video pacing, physical-only send color limit, nozzle variants and heater-preview display. Correct flow calibration lines, pressure-advance object definitions and printer-specific commands. |
| System profiles and translations | Add Namma and NOVTAU, add PrintaLot material profiles, update Prusa MK4/MK4S/MMU3, QIDI, Snapmaker, Sovol and others. Reinforced Elegoo materials have updated temperature ranges, density, material type or hardness. A previously valid cooler combination with ASA-CF or PLA-CF may require a compatible preset. |

## Bambu Studio changes

| Change | Disposition |
| --- | --- |
| AMS flow-map length (`672879c423`) | Ported. Preserve existing physical entries, resize after restoring virtual slots, and use the normalized vector in the returned full configuration. No HA inventory operation is performed by normalization. |
| Splash dismissal (`c328d9908e`) | Ported using Quack's weak reference and existing progress display. The splash can close while configuration continues loading. |
| Zero bottom support gap (`41c5403580`) | Orca already generated zero gap. Negative legacy values inherit the top distance. The G-code empty-layer check uses the top distance as its tolerance for nonpositive bottom distances, matching Bambu and preserving the previous zero-gap tolerance. |
| Print History Open Model (`ed7cbc6879`) | Bambu's remotely hosted Print History command is absent from Quack's web bridge. No bridge command was enabled. |
| Windows certificate and Windows 7 compatibility | Quack uses its own release signing and loads the relevant Windows DPI API dynamically. The Bambu-specific certificate change and startup logging shim do not apply. |
| H2D/X2D AMS group capacity (`2273faba1d`) | Orca passes `machine_info.max_group_size` into its grouping solvers and does not reread the moved-from vector. |
| Right-drag selection, Linux D-Bus path, fractional text size | Orca already checks the drag flag, Quack uses a slash-separated D-Bus object path, and the Orca emboss UI displays fractional height. |
| Split selected parts with brim ears, styled SVG as colored parts, per-letter rotation | Present in the Bambu source tag outside its published fix list. Orca's object-level split already carries object and volume settings. Selective part extraction and brim attachment use a different model. The two design features require separate import, geometry and 3MF persistence review. These three source-only changes are deferred. |

## QuackSlicer compromises

- Honor both saved-printer guards. A sliced 3MF and a project whose saved printer
  was kept by the user both retain that choice. Explicit printer sync and the
  existing dispatch checks still read the connected device.
- Keep Quack's HA bindings and rainbow preview out of G-code together with
  Orca's new per-slot device counts. Project files retain their slot values,
  HA identity and option keys. Per-slot variant broadcasts and empty device
  defaults are applied before serialization.
- Put Orca's first-layer organic tips into the existing physical support-layer
  schedule. Preserve Quack's exact-Z support and bottom-interface paths.
  Resolve small-perimeter percentages after reading object speeds while still
  accepting legacy non-nullable overrides.
- Use grouped visual rows when scrolling dropdowns, taking Quack's search field
  into account. Preserve the existing Windows/macOS data identity, Linux XDG
  migration and user-facing directory creation errors.
- Keep Quack's version, plugins and application identity, Wipe Tower by Object,
  projected color penetration, Wave Overhangs and release publishing gate.
  The optional hosted candidate build can run from a `codex/` branch. Only a
  build on `main` can supply the release matrix to the publisher.

## Qualification

- Review the upstream tests and the added AMS, legacy-gap and fork-specific
  cases with the native Windows build. The optional GitHub build also compiles
  for Linux x64 and ARM64, macOS Intel and ARM64, and Windows ARM64.
- Open a saved sliced 3MF and a project with an edited printer preset while
  a different printer is selected. Verify the saved printer, filament values,
  HA roll identities and sliced preview. Use copied projects and isolated data.
- Slice an organic support case with a low overhang and a separate bottom
  interface material in both layer-height modes. Slice a P2S project with a
  mixed filament and repeat AMS and HA sync. Compare toolpaths, nozzle context
  and physical-roll allocations before considering a release.
- Runtime UI, native suites, package verification and device acceptance are
  open until results are recorded. The [pull request](https://github.com/Weisni/OrcaSlicer/pulls)
  records checks against the candidate commit.
