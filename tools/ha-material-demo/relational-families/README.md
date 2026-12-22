# Shared filament families for relational Quack Materials

The source baseline is the complete 75-file relational component 0.13.13
synchronized at 7b1da19d4d. Changes in this worktree extend the component
directly. The legacy quack_material_demo namespace is a separate fixture.
The 76-file component 0.13.14 was verified on HA Core 2026.12.3.
The offline cutover required an exact source and database
match after Core stopped. Existing history and balances passed comparison.

## Local verification

From tools/ha-material-demo with the demo requirements and Python 3.12:

```powershell
$env:PYTHONPATH = "demo"
python -m unittest discover -s demo/tests -p "test_*.py"
node demo/tests/test_profile_family_editor.cjs
```

The optional review_group.cjs harness takes the path to inventory.js and
reads an offline JSON fixture from stdin with revision, spools, master and
optional select UUIDs. It invokes the real editor with simulated approval
and returns a request to stdout. It has no network access code.

## Contract

The HA store startup transaction migrates legacy nozzle references to
profile_members and profile_variants. A deterministic UUID per existing roll
prevents accidental merging. New forks receive a random UUID. Only digests
are referenced. Each context uses the existing canonical model, diameter and
flow key. General legacy profiles remain stored separately. Old clients read
the expanded per-roll projection and can still edit singletons. A shared
write without a matching review returns conflict. Existing immutable content
and the persistent Slicer cache remain keyed by canonical SHA-256.

In the HA roll editor open **Gespeicherte Düsenprofile**, then **Profilfamilie
wechseln**. Choosing another family replaces the entire context map for this
roll after comparison. Missing entries stay missing. Choose **Eigene Kopie
aller Varianten** to fork. Assign the roll with fewer variants to the complete
family only after reviewing all additions. Archived members remain visible
in shared reviews. Restore archived rolls before reassigning them.

In QuackSlicer select the roll for the current printer, nozzle and flow.
An absent exact variant requires explicit selection. Use **Project to Home
Assistant** and explicitly select the profile difference. One upload per
shared family is accepted per transaction. The review lists affected rolls.
Both native_apply and profile_variant enforce member checks in the write
transaction. Shared uploads require the reviewed inventory revision and
expected content digest. An intervening inventory event may require a new
review. Receipts make retries idempotent. No print or settlement is issued.

## Reviewed grouping

Open **Rollen zusammenfassen** on the active white SUNLU PLA Basic reference.
The editor preselects active rolls of that manufacturer and material only.
It keeps the two HF reference variants and proposes existing Basic 0.2 and
0.6 standard associations only if each has exactly one source digest. A
conflict requires manual resolution. Review the selected rolls and any
replaced or lost associations before confirmation. Other manufacturers
require manual selection. The server verifies the inventory revision,
all target members, material compatibility and the exact context and digest
of every source in one transaction. Repeating an unchanged plan adds no event.
This is a reviewed grouping action, not an automatic policy on future rolls.

The authority uses STRICT profile_contents, profile_settings,
profile_members and profile_variants tables. Settings are individual TEXT
values using Slicer serialization, including list syntax and nil markers.
They are not stored as a whole-profile JSON cell or converted into SQL
floats. Unknown keys survive immutable storage, recovery and regrouping.
The desktop rejects unsupported schemas. Variant replacement refuses to
drop stored keys. A fresh request key may add a replay receipt for an
identical write without advancing the inventory revision.

## Verification and release gates

- Isolated 0.13.13 source reconstruction from cached roll data, 52 memberships,
  78 context bindings, 44 content records. Full provider roll projection
  matched after migration (excluding family UUID) and downgrade.
- Five relational SQLite tests cover sharing, divergent K values, missing
  and independent contexts, stale writes, replay, manager edit/delete,
  recovery, reservations and downgrade. Registered HA views exercised with
  mocked accounts. Node tested actual editor methods with simulated confirmation.
- Windows x64 Release desktop target, CAD ON, QUACK_LOCAL_TEST=ON,
  FamiliesB710. All 880 build steps completed. All 15 native HA test units
  linked into an isolated runner, 213 cases and 1,893 assertions passed.
  The custom test runner and profile harness emitted MSVC LNK4098.
- 523 Python tests, 15 Node scripts and three REST simulations passed.
  Registered views used mock HA identities. Tests used temporary stores.
- Two copied P2S 0.8 HF 3MF projects, plate 1. The native harness used
  HaMaterialBinding, HaMaterialSource, PersistentCache and HaMaterialProfile
  to map project identities and encode the selected profiles. A test script
  inserted the generated binding records into disposable copies. The actual
  desktop executable sliced them via --load-filaments with separate data
  directories. Verified exported bindings, colors, context and G-code.
  K 0.037 emitted M900 only with PA enabled. This synthetic value is not a
  calibration. The original 3MF files stayed byte-identical.
- On 2026-12-22 the Windows FamiliesB710 desktop connected to isolated HA
  Core 2026.2.3 with 52 copied rolls. TabletMount saved only White after
  reviewing 20 members. Revision 2 became 3. Only P2S 0.8 high_flow changed
  (PA off to on, K 0.020 to 0.037). A fresh desktop process synchronized
  the seam project and emitted M900 K0.037 on plate 1. Its local volumetric
  limit of 30 remained local. The corrected build displayed the 40 to 30
  difference in Simple and Expert modes. To reproduce, discard the local
  difference in the TabletMount copy before editing PA and transfer it in
  the seam project. Slice plate 1 in each after sync, then import A1 again
  with profile and color. Both retained the 1/2 preview, disabled Slice plate
  button, identical per-project G-code SHA-256 and HA revision 3.
- Before the first manual sync, inspect both bound slots in the Windows
  sidebar. With the verified HA roster available, the imported placeholder
  shows the assigned variant and retains the local edit marker. Opening either
  project showed SUNLU PLA Basic and ELEGOO PLA +. Slice plate 1 before and
  after importing A1. Both kept PA off and K 0.020 until the explicit import,
  then emitted M900 K0.037 while retaining the local 30 mm³/s limit.
- Offline regression on Windows: start each project in its own test data
  directory with the loopback server stopped, once with the prior roster
  and 38 profiles and once with only the test configuration. Check the
  sidebar before sync and slice plate 1. All four runs used the embedded
  SUNLU PLA Basic ID in the sidebar and G-code, preserved the ELEGOO PLA +
  slot and retained K 0.020, PA off and 30 mm³/s. The name is display and
  export metadata only. It never authorizes an HA assignment or update.
- The production migration passed. Physical queue and print acceptance remain open.
  Never reuse production credentials or printers for the test.

## Offline recovery

Before any separately approved deployment, compare source hashes again,
save the full component and a consistent SQLite backup, verify a restore
on a copy and record membership decisions. Stop writers before switching
schemas. Startup uses the existing automatic pre-migration backup.
To downgrade a copy of the latest database, run profile_families.downgrade(db)
in a BEGIN IMMEDIATE transaction with foreign keys enabled. Check projected
bindings, foreign_key_check, integrity_check, balances, jobs and slots before
committing and reopening with the saved 0.13.13 source. This expands the
latest variants to individual rolls and removes membership. To undo a wrong
grouping, recover the original assignments from the pre-change snapshot.
Never overwrite later bookings with an older database.
