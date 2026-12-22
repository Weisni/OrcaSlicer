# Home Assistant filament inventory

## Relational component 0.13.14

The component in `demo/custom_components/quack_materials` extends the
75-file HA source snapshot checked on 2026-12-22, including the AMS loading
recipe, service definitions, material catalog and nozzle variant editor.
The separately named demo namespace remains a compatibility fixture.
Authoritative profile metadata and settings use STRICT SQLite tables, with
one canonical string per setting and immutable SHA-256 references. HTTP JSON
is a transport format. Test fixtures use the relational graph, dispatch,
preheat and operation receipt storage. The legacy migration test reconstructs
old leases before conversion.

The [family implementation](relational-families/README.md) was deployed on
2026-12-22 after a verified full backup. All 76 source files, exact variant
digests, physical mappings and incremental reads passed live verification.


This package contains the optional Home Assistant custom integration used by
QuackSlicer's material provider, its loopback test host, regression tests and
recovery tools. The domain `quack_material_demo` is retained for compatibility;
`mode: pilot` creates an unseeded persistent inventory for actual use.

HA owns physical-roll UUIDs, stock, slot assignments, customer/order history,
print attempts and published material profiles. Quack keeps a replaceable read
cache and durable pending request identities. Printer communication still uses
Quack's ordinary native connection.

## AMS loading recipes

The paired provider and the slot assignment coordinator enable
`POST /api/quack_materials/v1/loading-recipes`. Enable the supplied dashboard
at `/dashboard-filament`, including its `loading` view. The integration registers
the new card module. Reload an already open Companion or browser session after
upgrading. Keep the existing NFC enrollment and set
`filament_check_notify_service` to the intended Companion notify service.

1. In QuackSlicer, select inventory rolls in **Filaments**, open **AMS loading
   recipe**, review the proposed slots and send. Multiple indices using one
   physical UUID share a single step. With no valid slice, review the project
   selection and expect unknown quantities.
2. The configured sync user can preview, create and check progress. Retrying the
   same creation request with its original key returns the saved plan without a
   second push. If delivery is uncertain, open `/dashboard-filament/loading`.
3. Use an inventory administrator account on the phone. Open the plan, remove
   displaced rolls when instructed and wait for the empty sensor report.
   Arm a 90-second NFC check or identify the roll manually. On iPhone, hold
   the top edge of the unlocked phone near the tag and tap the NFC notification.
   Wait for a match, insert the roll and confirm the displayed code and slot
   after the sensor detects filament. A scan alone never assigns a roll.
4. Pause and resume as needed. Only the controlling device can confirm.
   Use **Drucker & Slots** for uncertain assignments. Cancel leaves completed
   physical changes intact. Quack checks the sent slots every three seconds.
   Once all rolls are confirmed, tap **Abschließen** in HA. Quack closes the
   dialog after verifying completion. Check the plate before printing.

Recipes and steps live in additive SQLite tables. Back up the integration,
dashboard and inventory database before upgrading. Keep the installed storage
variant when applying the changes. The tests in `demo/tests/test_loading_recipes.py`
and `demo/tests/test_loading_recipes.cjs` exercise simulated device I/O.

## Install and configure

### Relational storage on 0.13.12

The bundled 0.13.10 integration uses an older storage schema. Keep the existing
component on deployments using relational storage. The separate
[0.13.12 patch](patches/preheat-review-0.13.12.patch) updates only the preheat
admission check for a completed dispatch with outstanding consumption review.
It assumes the existing upload recovery changes are present.

Back up the component and the live database. Verify the SHA-256 of the original
`preheat.py` against `705b8c12d305382bfa4686a7bda194af7f94638247564dd335dc3f932ad5fc0c`.
In a temporary directory outside a Git checkout, use LF line endings for both
the module copy and the patch. Run `git apply --no-index preheat-review-0.13.12.patch`
and restore CRLF on the module. Its SHA-256 must now be
`8d75635895d565f0349a9ff53bfd428d8bd678724bd36f27eb656d91935591b9`.
Stop on a mismatch. With an idle printer and no pending dispatch, replace only
that module, check the HA configuration and restart Core. Verify telemetry,
inventory synchronization and unchanged material history.

### Quack Materials release integration

For `quack_materials` installations, back up the active component, configuration
and inventory database. Copy `demo/custom_components/quack_materials` into
HA's `custom_components` directory, retaining the current `quack_materials:`
settings and database name. Run the HA configuration check before restarting
Core. Keep one inventory integration active. An installation configured under
the legacy `quack_material_demo:` domain needs an explicit migration of the
configuration key with the existing database before using the release component.
The legacy `/api/quack_material_demo/materials` endpoint remains a supported alias.

Version 0.13.3 advertises `manual_external_mapping` for paired printers with
EXT enabled. Use the paired Slicer print dialog to send at least two selected
HA rolls through Ext with Multi-color with external enabled. Confirmed finish
books the reserved amounts per physical roll. Failed or interrupted external
prints whose consumption cannot be determined require reconciliation.

### Legacy demo and loopback setup

1. Back up HA configuration and the existing inventory before upgrading. Copy
   `demo/custom_components/quack_material_demo` into HA's `custom_components`.
   Do not copy a development database, generated labels or another user's files.
2. Merge `demo/configuration-fragment.yaml` into configuration using your actual
   printer identity, HA user ID and sensor entity IDs. Use a dedicated user for
   Quack inventory access; administrator-only assignment/recovery/NFC enrollment
   actions remain separate. The example contains placeholders, not credentials.
3. Run HA's configuration check, restart Core and check integration diagnostics.
   Preserve the prior component/configuration and database backup for rollback.
4. Add `/quack-material-demo/inventory.js?v=0.9.0` as a JavaScript module in
   dashboard Resources. Copy `demo/quack-material-inventory-dashboard.yaml` to
   the HA configuration folder and register it as a YAML dashboard if desired.
5. Connect Quack through its HA connection dialog using
   `http://homeassistant.local:8123/api/quack_material_demo/materials` or your
   own server's equivalent. Quack can keep the token in the OS credential store
   or for this session only. Do not put tokens into YAML, projects or scripts.

The supported slot topology is A1-A4, one HT1 and EXT on the paired P2S. Set
`enabled_slots` to the subset actually present; default is all six. Unassign
occupied slots and resolve pending jobs/metadata writes before disabling them.
Additional printer models or AMS address maps are not automatically supported.

Coordinated printer metadata assignment is opt-in through `printer_assignment`.
It validates actual slot entities and idle status, updates the verified printer
substitute and real color, and retains the real HA material/profile/UUID. It
does not load or unload filament. Current substitute support is PLA/PETG and
TPU on the external slot; unsupported material/slot combinations stay blocked.

## Profiles, labels and recovery

Complete filament profiles transfer only through explicit selection or checked
synchronization. Their digests include effective settings and G-code; profiles
remain subject to printer/nozzle compatibility checks. Background polling reads
small profile summaries and never installs or applies settings.

QR and NFC share physical roll UUID identity. Link each Companion device in
Scan & slots before relying on device-specific NFC navigation. Write NFC opens
the official iOS app's writer; confirm writing there and test the physical tag.
A scan opens the assignment review without assigning or loading filament.

Use [RECOVERY.md](demo/RECOVERY.md) to export and verify a complete ledger,
profile and pending-request backup. Run its commands from this package folder,
where `demo/` and `tools/` are siblings. Recovery data contains private business
and material information and must stay outside source control.

## Optional verification of manual EXT loads

Set `filament_check_notify_service` under `quack_materials` to the Companion App
notification service for the printer operator. For a uniquely identified P2S
load, Quack sends the reserved roll identity to Home Assistant. The notification
names the roll and opens an optional check for its NFC tag or QR identifier.
The form also accepts a pasted QR link or roll UUID. A matching scan dismisses
that push notification and leaves the check result visible in Home Assistant.
The operator can continue directly on the printer. A check only compares roll
identities and makes no changes to printer slots, stock or print controls.

Administrators can call `quack_materials.test_filament_check` with `slot: A1`
or another occupied slot to verify the phone and scan path without printing.
The dummy uses a separate notification tag and expires after 15 minutes.

## Orders, costs and invoices

The original customer/order chooser remains part of Quack's print-start flow.
HA-preflighted physical roll UUIDs remain fixed while selecting an order or
creating a customer/order. Cancelling does not reserve or dispatch a print.

After printing, use Quack's print-history editor or HA **Prints > Change order**
to assign, move or unassign a job. Both use HA as the writable authority. An
outdated edit is rejected rather than overwriting a more recent change.
Assignments never book material consumption again or alter the recorded
quantities, runtime or cost-rate snapshots. Reopen a closed target order and
restore archived orders before moving jobs. Personal/unassigned prints stay
outside customer invoices until explicitly assigned.

HA **Costs & invoices**, or an order's **Costs / invoice** action, shows the
same material, electricity, wear, maintenance, repair, design, other-cost,
waiver and discount calculations as Quack. Deliberate compatible-currency roll
price corrections affect current cost previews in both clients; historical
material identity and stored accounting rows are retained. Mixed currencies
are reported instead of silently combined. Estimated consumption and open-job
costs remain provisional.

**Create invoice** requires explicit issuer, recipient, number, dates and tax
treatment. HA stores an immutable snapshot with a unique invoice number and
safe retry identity; later order corrections do not rewrite it. Reopen saved
invoices to download HTML/text or use **Print / Save as PDF** in a supporting
browser. This does not mark an order paid or replace its separately recorded
invoice amount. The recovery bundle includes invoice snapshots and issuer
defaults. Quack's existing native PDF exporter remains available.

## Development checks

Python 3.12+ and Node.js are used by the regression suite. From this package
folder, install `demo/requirements.txt` in a virtual environment, then run:

```sh
python -m pip install -r demo/requirements.txt
PYTHONPATH=demo python -m unittest discover -s demo/tests -p 'test_*.py'
```

PowerShell equivalent for the test command:

```powershell
$env:PYTHONPATH = 'demo'
python -m unittest discover -s demo/tests -p 'test_*.py'
Get-ChildItem demo/tests/test_*.cjs | ForEach-Object { node $_.FullName }
```

The loopback host is started with `python demo/server.py`; use a separate
temporary database for tests. It deliberately does not expose a public network
listener. Never use its seeded demonstration stock as a production inventory.

## Progress and open checks

- Implemented: central stock/job authority, row/field conflict detection,
  permanent receipt identities, paged native snapshots, complete profile
  payloads, supported slot subsets and isolated recovery verification.
- Regression tests cover inventory, lifecycle, transport, access boundaries,
  profiles, browser controls and recovery. Native client tests live in the
  repository's `tests/libslic3r` suite.
- Cross-platform Quack builds, release assets and each installation's migration
  require separate verification. Physical NFC writing, cold starts, two-phone
  isolation and printer firmware interoperability require device acceptance.

The package intentionally excludes private deployment scripts, real inventory
snapshots, generated labels and uncalibrated demonstration filament presets.
## Nozzle-specific material profiles

HA stores effective profile variants separately from each physical roll's legacy
profile association. The context is `{printer_model, nozzle_diameter, flow_type}`;
the key is `printer_model|nozzle_diameter|flow_type`. Printer models must be nonempty,
at most 128 UTF-8 bytes, and contain no `|`. Diameter uses a canonical positive
decimal string such as `0.4`; flow is `standard` or `high_flow`.

An explicitly confirmed `native_apply` change can supply `profile_context`,
`material_profile`, and `expected_profile_sha256`, with empty `fields` and
`expected` objects for a profile-only change. The expected digest is the current
digest for that exact context, or null when adding a new variant. Upload validation,
receipt replay, and rollback join the existing inventory transaction. A supplied
`filament_preset_id` must match the profile envelope; variant saves preserve the
legacy association, other contexts, roll UUID, stock, slots, and native history.
ASA+ physical products explicitly use the ASA slicer family; other materials must
match exactly.

Full snapshots contain `material_profile_variants` keyed by context. Provider
views expose profile summaries and advertise `material_profile_variants_v1`.
`/profile?spool_uuid=...&sha256=...&context=...` downloads a digest-pinned exact
variant; omit context to retain the legacy download behavior. Missing or stale
profiles return the existing conflict response. Existing databases gain an empty
variant table without relabeling old profiles; recovery exports preserve both
stores and older bundles remain importable.

Progress: 235 backend tests, ten JavaScript test files and 410 native tests pass.
Coverage includes actual nozzle transitions with saved and edited local overrides,
material-family checks, digest-pinned variants, independent CAS, rollback and
recovery. Independent review identified and verified fixes for capability-envelope
parsing and native compatibility replacement. The backed-up live 0.10.0 migration
preserves existing inventory and accounting tables. Native isolated acceptance
passed cancellation, same-family selection, two full profile uploads for 0.4
standard and 0.8 high flow, digest-pinned reload and automatic nozzle switching.
The backed-up local runtime also selected the real HA HT1 ASA+ roll at 0.8 high
flow. Renewed final-head cross-platform CI and release-asset checks remain required
before publication. No physical print was performed for this change.

Selecting a roll applies its saved compatible profile for the active nozzle.
If none resolves, choose an installed compatible same-family profile; the picker
explicitly associates its effective settings with that roll in HA before using
the acknowledged profile. Cancelling leaves project selection and HA unchanged.
Subsequent profile edits stay local until **Project to Home Assistant /
Synchronize now** is confirmed. That explicit save updates only the current
printer/nozzle/flow variant. Switching
nozzles loads an existing variant only for an unchanged HA profile baseline;
local overrides are retained and incompatible profiles block print dispatch.

## Incremental reads and immutable profiles

Authenticated `/sync?generation=...&revision=...` reads return a small marker for
an unchanged database. A changed result contains one transaction's provider
metadata and schema-8 stable-key row upserts/deletions. Missing older history or
server restart produces a complete reset; legacy paged endpoints remain usable.
The server bounds its retained history to eight baselines and 64 MiB of Python
objects. Current generation/revision reads stay cheap even if a graph is too
large to retain as a baseline.

`/profile_content?sha256=...` retrieves immutable published content independently
of its current roll association. Existing profiles are backfilled and profile
content/association writes commit together. Recovery preserves historical
contents. The provider view includes every currently published base/variant
summary, deduplicated by full envelope digest.

The native client preloads these contents asynchronously, reuses a persistent
endpoint/schema/digest cache and installs compatible managed copies without
changing the edited material preset. Cached inventory and complete content can
restore an offline roster; print-start still requires fresh HA checks.

Local implementation validation: 258 Python component tests, focused native
transport/import/profile regressions and changed Windows GUI translation units.
The synthetic 1,000-customer comparison uses 123 bytes for an unchanged read and
4,066 bytes for one changed row, versus 1,092,156 bytes across 16 legacy requests.
Release CI, rendered acceptance and deployment remain separate tasks.
