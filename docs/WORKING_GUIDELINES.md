# Working guidelines

These guidelines record user-provided project instructions for later work.
Consider them before every command, together with the applicable `AGENTS.md`.

- Write code and Git-facing project documentation in English unless requested otherwise.
- Write change summaries, conclusions, and diagnostic reports in German.
- Maintain the root `README.md`, including open tasks, progress, and findings.
- Keep AMS loading recipes in the Filaments toolbar as a recipe icon with
  an upload arrow. A user-initiated send should
  notify the configured iPhone and open the saved recipe. Offer both NFC and
  manual identification, then require explicit placement in the indicated slot.
  Keep recipe creation separate from printing, heating, reservations and usage.
  Preserve the existing roll, assignment and NFC authorities.
- In the recipe dialog, distinguish present rolls from pending loads, protect
  their occupied slots, show swatches, and require approval for replacement.
  Follow the slicer's language and size the dialog to its contents.
- Show mounted roll icons using the bound inventory, printer and spool UUID.
  Keep the project preset and its edits intact when its name differs from the
  original HA preset. Refresh sent recipes automatically and explain the NFC
  scan and explicit placement confirmation on the phone.
- Protect the project nozzle on reopen even when the selected preset matches
  and no printer choice dialog appears. Retain manual printer synchronization
  and the independent installed-nozzle check at print submission.
- Record durable working instructions in this file; distinguish proposals in
  implementation plans from accepted project requirements.
- Follow the repository's C++ style, cross-platform requirements, and test
  conventions. Preserve compatibility with existing projects and profiles.
- Optional features must preserve existing behavior when disabled. Profile or
  format changes require an explicit migration strategy.
- Preserve unrelated local work. The non-planar slicing investigation is research
  and planning; its feature implementation and physical validation remain future work.
- For order archiving and UI improvements, implement reversible archiving that
  preserves print history and costs, verify existing database migration, and
  review the QuackSlicer management workflows for practical usability issues.
- Keep order filters adjacent to their results, with compact actions and a clear
  visual hierarchy. Show status as the first order column and sort primarily by
  status, then alphabetically by the displayed order name. Validate the rendered
  interface with representative synthetic data, including filtering and resizing.
- For the automatic bed-arrangement task, keep the original
  `Downloads/Bottle Thread Game V2.3mf` unchanged and inspect/test only a copy.
  The user withdrew the additional adaptive/grid arrangement feature on
  2026-09-26 after finding the existing tool. Restore the original arrangement
  implementation; retain order archiving, unrelated UI changes, and the startup
  correction. The earlier arrangement implementation request is superseded.
- For the non-planar slicing task, research public primary sources, inspect the
  QuackSlicer baseline, and document a concrete integration plan with evidence,
  dependencies, risks, validation, and unresolved questions.
- P2S research must distinguish explicit P2S experience from other printer
  models, vendor claims from independent results, and software defaults or
  proposed experiment settings from measured hardware limits.
- For support-interface corrections, verify contact presence, material, gap,
  and extrusion-volume intersection with the model. Layer/path counts alone
  do not establish correct placement. Preserve source project snapshots and
  recheck the latest saved project when its settings or instances change.
  Check the configured layer count on the selected interface filament when
  using separate base and interface filaments.
- For standard 3MF color-import corrections, preserve the original input file
  and check object-level filament defaults alongside volume and painted-face
  assignments. A complete filament list alone does not establish correct mapping.
- HA material profiles are authoritative saved baselines. Publish a newly
  associated saved profile before using its HA copy; retain unsaved local
  material edits until explicitly discarded or synchronized.
- Show the original human-readable material profile name in HA filament labels
  and editors. Keep content hashes internal, preserve selection by internal ID,
  and restore display metadata for already downloaded profiles after restart.
- For HA performance acceptance, launch the test EXE directly with live data,
  import the supplied Whinny project with Replace and all parts in one group,
  check profile identities and empty comparisons after repeated spool changes,
  and record UI responsiveness separately from network completion time.
- The 2026-10-10 HA extension deployment and Core restart were explicitly
  authorized with backups. Verify the active component and its aliases before
  deployment; preserve newer NFC, payment, consumption and order features.

Source: user instructions and the root `AGENTS.md`, recorded 2026-09-24.

- The 2026-10-15 HA recovery authorizes SSH installation and the required Core
  restart. Keep authenticated SSH access open while needed, compare the active
  integration with the prepared patch, and back up live files and the database
  consistently. Preserve newer features, history, profiles and inventory. Never
  infer zero consumption from an aborted warm-up or start a physical print for
  this recovery. Diagnose invalid imported values independently of stuck jobs.

- For project-load crash fixes, preserve original 3MF files and production profiles, reproduce with a separate data directory, and verify complete GUI import rather than treating a CLI import or waiting version dialog as acceptance. Refresh the imported edited printer preset without reselecting or discarding it.
- A separate data directory alone does not isolate Windows Credential Manager. A startable local test variant must use its own application identity and credential-service name; preserve production credentials and verify the exact runtime before handing it over.
- For the explicitly authorized 2026-10-14 crash-fix release and print, use a copy of the Threaded-Divider-V2 project. Put only FitThread and its test TensionNut at the center of a new Cool Plate SuperTack plate. The user confirmed the clean installed plate and 0.4 mm TCHF nozzle. Verify the only black PLA in AMS 2 Pro (expected slot 4) before starting one print on Duck Poop P2S. Publish only the reviewed crash fix after required CI passes at the exact reviewed head; preserve unrelated work. Stop the affected step if hardware, material identity, or access cannot be verified.

- The 2026-10-15 preheat investigation and extension are local preparation only.
  Preserve Cancel and bed restoration when adding manual chamber-wait skipping.
  Analyze chamber history together with bed temperatures, print status and air
  mode; distinguish a measured plateau from a fixed device limit or heat-soak
  acceptance. Do not heat, start a print or install a new slicer for these checks.
- A P2S door opening must invalidate plateau evidence, including short open/close
  events between polls. Require temperature recovery and a new full window before
  plateau release. HA-controlled preheating is an evaluated alternative, not an
  instruction to install or activate a heater controller in this task.
- The requested HA preheat concept must cover cancellation, connection failures,
  manual operation and recovery actions, Quack crashes, two Quack instances and
  HA restarts. The user's current print is already running; concept work does
  not authorize changing that print or deploying a preheat controller.

- The later 2026-10-15 implementation request authorizes local job-bound preheat without a queue and implementation/staging in HA. It supersedes concept-only scope. Preserve the running print: no heater commands, printer-mode changes or Core restart affecting it. Verify staged versus active deployment and retain SSH access while needed.

- The user authorized live changes to Duck Poop's Bedienung dashboard section on 2026-10-15: expose temperature/fan controls and manual preheat activation. Preserve existing print guards and unrelated dashboard content, back up first, save through HA's supported editor, and verify the installed export. Do not send heating or print commands as an installation test.
- The subsequent UI correction keeps Duck Poop's Bedienung compact: show actual/target temperatures with pencil actions, remove individual fan controls, and reveal preheat target inputs only when editing. Preserve the existing print guards and manual-preheat ownership/safety behavior.
- The subsequent local test-build request authorizes a runnable isolated QuackSlicer build containing the corrected material chamber target and job-bound HA preheat. Prepare copied profiles and separate credential storage, retain production installation/settings/associations, and cap compiler workers at two. Enable the matching HA job-preheat mode only after the runtime is ready and the printer is confirmed idle; never start a physical print or heat as a build test.
- For the reported manual HA preheat failure, diagnose browser, durable attempt and printer feedback before changing the controller. Preserve user-started attempts and temperatures. Verify the HTTP browser environment explicitly; install a narrow backed-up correction and leave physical heating acceptance to an explicit user start.
- The later 2026-10-15 preheat correction explicitly keeps heating an existing job with an open door; door openings still invalidate readiness and require recovery plus a fresh plateau window after closing. The user also explicitly chose automatic restoration of the job target after a reported zero bed target; stopping requires cancelling the preheat job. Keep protection enabled, enforce the original expiry, require fresh idle telemetry and a confirmed restored target, and do not revive already terminal attempts.
- For the subsequent follow-up, manual preheat is advance warming and a matching print must take ownership atomically. Preserve project material selections and repair readable HA names after reopen. HA failures must leave the send dialog recoverable. Use the released 2.5.23 baseline and accurate test-version resources. The user explicitly requested full available PC performance for the rebuild, superseding the earlier two-compiler limit for this task. Preserve the running test session/profile and do not initiate a print.
- The later deadline correction explicitly permits one automatic additional stabilization allowance of up to 15 minutes when fresh idle telemetry and confirmed heating remain valid. It supersedes the earlier strict original-expiry rule only for this bounded allowance. Never revive terminal attempts or renew manual holds automatically. Door events still invalidate readiness and require recovery plus a fresh window. The user also authorized temporarily stopping manual preheat for installation; verify cancellation, idle status and zero heater targets before the Core restart.
- An already reached chamber target bypasses chamber plateau waiting. Preserve bed conditioning and all fresh dispatch/safety checks. If target-only readiness loses its target before dispatch, revoke it; do not confuse it with a proven plateau. After closing the door, a fresh temperature still at or above target is sufficient, while lower-temperature plateau release still requires recovery and a new window. Failed pre-restart checks must stop the dependent restart; never issue it unconditionally after a diagnostic tool call.

- The 2026-10-22 correction authorizes editing the recorded HA print status for
  every source and state, including physically running prints. Treat this as an
  audited display correction: preserve the observer link, native stock lifecycle,
  reservations and existing consumption. Unknown consumption must remain unknown.
  Keep explicit settlement and consumption review available independently of the
  display status. Printer-panel Print Again attempts must export complete native
  job rows, including legacy rows, without rewriting historical values.


## Orca Alpha integration request (2026-10-30)

- Audit the new official Orca Alpha and plan complete availability in Quack,
  explicitly retaining all user-introduced features. Maintain root
  `AGENTS.md` with actionable project and integration instructions.
- This request authorizes audit/planning/documentation. It does not request
  source integration, builds, HA deployment, physical commands or publication.
- The full-tag merge is a proposed approach; use the design, T0-T9 plan and
  coverage/shared-path ledgers together. Refresh the pinned baseline before
  implementation and preserve unrelated work in every checkout/worktree.
- Require explicit coverage for virtual mixes versus physical stock,
  nozzle/HA variants, plugin/agent lifecycle versus accounting/preheat,
  per-object towers, projected paint, Wave Overhangs and existing fixes.
- Before porting custom features, assess how far unmodified official Orca's
  standards can replace them. Prepare reproducible stock-Orca user trials,
  document full/partial coverage, missing behavior and adapter/plugin needs,
  and let the user choose adoption or custom-code retirement. Preserve required
  outcomes and unresolved custom behavior; no removal is implied by planning.
- Home Assistant material management is required for any move to stock Orca or
  plugins. Preserve HA ownership of rolls, stock, reservations, settlement and
  saved profiles when evaluating a replacement.

- The 2026-10-30 follow-up authorizes executing the integration plan and preparing an isolated local test build. The user selected the newer Orca 2.5.0 Beta. Retain production app/configuration/credentials and all custom behavior pending replacement decisions. This does not authorize production HA deployment, heating, physical sends or publishing.

- The 2026-10-30 acceptance follow-up requests connected HA checks across material
  selection, profile synchronization, local edits, nozzle/flow context and restart.
  Test the complete user-visible chains in the isolated Beta package, using a
  loopback fixture for writes and fault injection. Preserve the user's active
  project in a separate copy before changing its test state. The duplicated
  custom nozzle/flow control may be replaced by the native Beta control while
  preserving device restrictions, plate mapping and HA UUID/profile authority.
- For the 2026-10-30 material acceptance project, the user explicitly chose A4
  for physical filament 1; retain A3 on filament 2 and the virtual 50/50 mix on
  filament 3. This replaces the earlier pending Copper-versus-ASA clarification
  for this test project only. Preserve a separate copy of the current user state.
- On 2026-10-30 the user authorized extensive application validation followed by
  release publication only after the final checks pass. This supersedes the
  earlier local-build-only publication restriction. It does not authorize live
  HA installation, physical heating/printing or changing production profiles.
- The release-channel reply explicitly selects QuackSlicer 2.5.25 as a regular release, superseding the provisional 2.5.25-beta preparation. Keep the Orca Beta source basis explicit in the release notes; final publication still requires the agreed checks.
- The user explicitly selected a direct fast-forward of remote main after the
  candidate platform CI passes, rather than a pull request review. This applies
  only to the current 2.5.25 release task; subsequent main-build and package
  checks still gate publication. Preserve the dirty primary checkout.
- For the overnight continuation of the 2.5.25 release task, monitor the account's
  weekly Codex consumption and stop immediately at 50 percent used, with no
  further work or reset redemption. Prefer scripted verification and compact
  CI polling; use manual GUI checks only when automation cannot establish the
  required behavior. Publication remains conditional on the agreed release gates.

- On 2026-11-11 the user authorized adopting verified Orca standard paths in a
  new local Quack build while continuing to use the previous build. Retain
  Quack-specific capabilities and HA authority. Use a separate app identity
  and a profile snapshot from the installed version for parallel testing.

- The HA material import must honor Orca's automatic flushing preference and
  use its existing flushing calculator after applying the selected project
  colors and profiles. Preserve manually set values for unaffected material
  pairs and verify with a separate local test build.

- The user confirmed the HA flushing fix and requested it together with the
  preceding test-build changes for the next regular QuackSlicer version.
  Keep the regular build identity and qualify the exact release candidate.

- Run one manually dispatched, hosted Windows x64 release build on `main`.
  Run the release, Windows build-script, HA, profile-slicing and native unit
  checks, and keep file-scoped PR checks. Publish only verified packages from
  that exact run. Maintain cross-platform source compatibility.

- Keep the open project's filament slots and HA roll bindings when changing
  nozzle diameter on the same single-extruder printer model. Cover the P2S
  0.4 to 0.6 mm switch with Rapid PETG in A4 and PLA in A1.

- Keep supported nozzle flow choices editable in the project when the physical
  printer is connected. Users can switch Standard and High Flow without printer
  synchronization. Use the chosen flow for HA profile lookup and retain the
  installed-nozzle check at print submission.

- In the filament picker, match all search terms across the row as the user
  types. Preserve partial and fuzzy matching, including `goo` for ELEGOO and
  `pla goo` for ELEGOO PLA. Display physical rolls in slot, material, material
  name, profile, remaining weight and ID order. Keep the UUID as identity.

- Keep filament search independent of user-defined roll label templates.
  Preserve configurable list and selection formats, remaining weight and
  short ID in the default, and show closest known colors first when a target
  color is given. Validate with isolated data before a user preview.

- Make filament filter fields editable with keyboard-driven fuzzy suggestions.
  Show each field's query syntax, a live count and selectable results together.
  Keep mixed-color suggestions tied to their physical source identities and
  label the predicted result separately from measured print output.
- For mixed filament search, a target color and the checkbox must suffice.
  Optimize the ratio independently for every eligible roll pair and show the
  best ratio with its prediction. Only constrain ratios on explicit request.
- Selecting a mixture adds the entire recipe to the project. Reuse matching
  physical source slots and add missing rolls before creating the virtual
  filament. Preserve the existing assignments and avoid duplicate mixtures.

## Print upload recovery
- Automatic HA synchronization must not wait on the GUI thread for an inventory network operation. Preserve queued state changes and retry deferred publication without starting duplicate requests.
- Check the current paired printer state before admitting the next job. A terminal dispatch with consumption pending must not retain an idle printer. Keep active prints, pauses, unsafe or stale telemetry, in-flight dispatches and competing preheat operations protected. Never infer zero consumption.
- When handling a failed QuackSlicer upload, automatically release only the matching proven pre-start failure after at least 15 seconds of continuous fresh paired idle telemetry. Preserve unknown consumption and review on ambiguity, interruptions or any sign of a printer start. Keep retry user-initiated. Never send a physical retry from receipt reconciliation.

### Shared material profiles

Review the actual roll-to-context assignments, including missing and archived
entries, before proposing groups. Record the snapshot date and distinguish
cached data from installed state. A name or digest alone does not establish
material family membership. Require positive review of affected rolls for
shared changes. Preserve local project edits and all unrelated contexts.
Check the installed storage schema against the exact source baseline before
preparing a deployment. This comparison conveys no production permission.

For the reviewed SUNLU PLA group, use the active white Basic roll as the
0.4 and 0.8 high-flow reference. Supplement it with the unambiguous active
Basic sources for 0.2 and 0.6 standard flow. Do not copy parameters across
contexts, include archived stock or infer a new calibration from a test
sweep. Other groups need compatible material, provenance and an explicit
membership review. This policy does not grant live migration permission.

Keep the human-readable filament name in desktop G-code after HA sync,
including local project overrides. Treat managed preset keys as internal
identities. Verify the complete output of both copied projects before and
after sync and after an identical repeat import.

## Scheduled upstream synchronization

- Review open fork pull requests first. Integrate applicable official OrcaSlicer
  releases and Bambu Studio fixes missing from OrcaSlicer through a pull request.
  Ask before porting useful, stable-looking development branch changes.
- Document the change list, compatibility risks and concrete compromises in the
  PR. Prioritize Windows x64 locally and cap build workers to leave CPU capacity
  available. Use hosted validation for the remaining platform targets.
- Merge and publish when the reviewed candidate needs no further checks and the
  release build and packages pass the project's qualification gates.
