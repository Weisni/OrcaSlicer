# Quack Materials: versionierte REST-API und Druck mit Nachfolgerrolle

## Ziel und Grenzen

Home Assistant bleibt für Rollen, Bestand, Reservierungen und Buchungen maßgeblich; QuackSlicer behält Slicing, Druckerzuordnung, Upload und Start. Ein zu kleiner Lagerbestand darf ein bewusst gewähltes Drucken ohne Bestandsbuchung nicht blockieren. Gerätetür, Gerätefehler, falsche Materialzuordnung, laufende Drucke und unklare Versandresultate sind davon getrennt. Ein Druckerwechsel, ein unbekannter Druckstatus oder ein neues Material ersetzen nie eine Bestätigung.

## API-Vertrag und Übergangsphase

Basis: `/api/quack_materials/v1`, dieselbe Home-Assistant-Authentifizierung und dieselben rollenbezogenen Berechtigungen wie heute. Alte Pfade unter `/api/quack_materials` und dem Demo-Alias behalten Payload, Rechte, Statuscodes und dieselbe Datenbank. Die neuen Pfade nutzen dieselben Handler, keine zweite Bestandsführung.

| Bereich | REST v1 in dieser Stufe |
|---|---|
| Aushandlung | GET /capabilities |
| Rollen und Slots | GET /materials, GET /inventory, GET bzw. POST /printers/slot-assignment |
| Änderungen und Wiederanlauf | GET /sync, GET /inventory/pages, GET /recovery |
| Unveränderliche Profile | GET /profiles und GET /profile-content |
| Geschäftsdaten | GET /accounting; Übergangsadapter POST /inventory/commands/{action} |
| Druck | POST /print-jobs/{job_uuid}/transitions/{command}; POST /print-jobs/{job_uuid}/settlements für beobachtete, beendete Drucke |
| Vorwärmen | GET /print-jobs/{job_uuid}/preheat, POST /print-jobs/{job_uuid}/preheat/{command}, /manual-preheat |
| Material-/NFC-Werkzeuge | /filament-checks/{ident}, /nfc/{action} |
| Bestandsvorschau | POST /stock-plans/preview, ohne Reservierung oder Buchung |

Die optionale Nachfolgerrolle kann bei der Nachprüfung beobachteter Drucke über die HA-Oberfläche oder atomar über den Settlement-Endpunkt gebucht werden. Ohne Nachfolger bleiben UI, Bestandswerte und Datenbankformate rückwärtskompatibel. Im Bestand sind die beiden bestätigten Mengen getrennt sichtbar. Diese Funktion reserviert vor dem Start noch keinen Nachfolger.

Jobübergänge setzen UUID und Kommando aus dem Pfad; Die bestehenden Aktionen `prepare_print`, `dispatch_result`, `bind_external_id` bleiben erhalten. `reserve_untracked` und `release_untracked` erfassen und beenden ausdrücklich ungetrackte, noch nicht gestartete Druckversuche. Der bestehende Idempotenzschlüssel und sein Fingerprint bleiben erhalten, auch wenn ein Request einmal alt und einmal neu gesendet wird. Ein Retry nach einem verlorenen HTTP-Ergebnis fragt zuerst die gespeicherte Identität ab und startet niemals denselben physischen Druck erneut. GETs bleiben frei von Hardware- und Bestandsänderungen. REST-Version, Datenbank-Schema, Profil-Schema und Capability Flags sind getrennt. Ein alter Slicer darf nicht einfach eine URL mit /v1/materials als neue Basis erhalten: seine Geschwisterpfade werden noch nach altem Muster gebaut. QuackSlicer und HA-Weboberfläche wechseln erst nach expliziter Capability-Aushandlung auf die v1-Pfade.

## Nachfolgerrolle und Druckfreigabe

- **Normal**: bestehende Zuordnung, Reservierung und Buchung unverändert.
- **Mit Nachfolgerrolle**: QuackSlicer zeigt Bedarf, Bestand und Fehlmenge in Gramm. Der Nutzer wählt eine zweite physische, aktive Rolle gleichen Typs und Durchmessers; im Dialog zusätzlich Hersteller, Produkt, Farbe und Profil anzeigen. Der Slicer startet auf dem ursprünglichen Slot. Weder ein Alias noch ein neuer Projekt-Filamentindex ersetzt den tatsächlichen physischen Wechsel. AMS Auto-Refill nur, wenn der Drucker die richtige Rolle als kompatiblen nächsten Slot erkennt; sonst ist der Wechsel manuell. Keine Druckerbefehle zum Umlegen der Rollen aus der Bestands-API.
- **Ohne Bestandsführung**: genau für diesen Versuch ausdrücklich bestätigt. Keine Schätzung als Verbrauch, keine Reservierung der optionalen Rolle und keine Bestandskorrektur. Live-Drucker- und Materialprüfungen, Tür, und erforderliche serverseitige Vorwärm- bzw. Ausführungsprüfungen bleiben verpflichtend. Keine globale Einstellung.

Beispiel: Bedarf 120.000 mg, Restrolle 35.000 mg, Nachfolgerrolle ≥85.000 mg verfügbar. Die Vorschau plant 35.000 + 85.000 mg; erst eine spätere, atomare Reservierungsfunktion hält diese Mengen. Ein Druckabbruch vor dem Wechsel bucht die belegte Menge der ersten Rolle und null auf dem Nachfolger. Nach dem Wechsel soll eine eindeutige Beobachtung oder eine Bestätigung beider tatsächlicher Mengen Voraussetzung für die Buchung sein. Nur `FINISH` oder die Schätzung beweisen keinen Wechsel. Ein unklarer Zustand landet zur Prüfung; kein geratener Abzug, keine negativen Bestände.

## Folgestufe: dauerhafte Ausführung ohne zweite Wahrheit

1. Repräsentiere ein Druckfilament einmal (Printer Mapping); hinterlege seine Buchungsabschnitte `primary` und `successor` getrennt. Interne Schlüssel: Job-UUID plus Filamentindex und Rollenfunktion. Keine synthetischen Filamentindizes. Bei bestehenden Druckjobs entsteht genau der bisherige primäre Abschnitt; SQLite-Migration atomar und nach Test auf einem kopierten Bestand.
2. Geplante Schnittstellen: POST /print-jobs (Reservierung oder explizit ohne Tracking), GET /print-jobs/{job_uuid} (Status/Receipt), POST /print-jobs/{job_uuid}/settlements (einmalige Abrechnung auch für reservierte Drucke), POST /print-jobs/{job_uuid}/release (nur nicht gestarteter Versuch). Gemeinsame Bestands-/Reservierungslogik für v1, Altclient, Wiegen, Archivieren und Wiederherstellung. Server bestimmt Revisions- und Reservierungsgrenzen; Request-Schlüssel und kanonische Daten werden in derselben SQLite-Transaktion gespeichert. Bei veraltetem Stand 409, bei falscher Berechtigung 403, keine Teilbuchungen.
3. Ein ungetrackter Versuch verwendet mit `reserve_untracked` einen persistierten, frisch autorisierten Druckversuch **ohne** Stock-Hold. Das ermöglicht weiterhin serverseitiges Vorwärmen, Statuszuordnung und Schutz vor doppelter Übermittlung. In diesem Modus meldet der Client keine Verbrauchsschätzung an die Bestandsbuchung. Der Drucker darf einen unbekannten Anlauf nie automatisch wiederholen, auch nicht wenn die Tür nach dem Putzen geschlossen wurde.
4. Bestehende Legacy-Druckaufträge, bereits gestartete Drucke, Reservierungen und Quittungen sind Bestandsdaten. Der alte Writer wird bei aktivierten Rollover-Jobs erst nach Abwärtskompatibilität freigegeben; sonst Schreibkonflikt statt Datenverlust. Keine ABI-/Profiländerung für G-Code.

### Target REST resources after the compatibility adapters

Routes in this table describe the full migration design, not additional endpoints shipped by the candidate. Keep the existing permissions and validation on the canonical command handlers. Moving a verb to a resource does not grant a broader permission.

| Existing action or path | Proposed resource under /api/quack_materials/v1 | Contract and consumers |
|---|---|---|
| materials, inventory, native_snapshot, sync | GET /materials, /inventory, /inventory/pages, /sync | Desktop and HA UI. Keep incremental generation, revision, stable cursor, and full reset behavior; do not make a per-row request for sync. |
| create, edit, archive, restore, weigh, profile | POST /spools; GET/PATCH /spools/{id}; POST /spools/{id}/lifecycle-events and /stock-events; PUT /spools/{id}/profile | Split metadata from the stock ledger. Archiving is reversible and preserves history. A stock event records physical quantities in integer milligrams. Current create-only users cannot edit or weigh. |
| Material/profile catalog and supplier metadata | GET /materials and /profiles; catalog metadata on existing records initially | Keep profile reads immutable and retain hashes. Defer independent supplier/product IDs until the existing metadata has an exact, collision-safe mapping; don't silently merge existing products with the same display name. |
| assign and coordinated slot assignment | GET /printers/{id}/slots; PUT /printers/{id}/slots/{slot}/assignment | Same per-slot revision, device pairing, active-job and pending-repair safeguards. Continue using the coordinated assignment handler, not a separate raw write. |
| customer, order, job_order, order_cost_items, order_paid, create_invoice | GET/POST /customers and /orders; PATCH /customers/{id} and /orders/{id}; PUT /print-jobs/{id}/order and /orders/{id}/cost-items; POST /orders/{id}/payments and /invoices | Preserve account access, record history, invoice snapshots, existing payment semantics, and write conflicts on settled records. No DELETE or implicit payment. |
| provider_job, reconcile_observed, reconcile_provider, discard_provider, set_print_status, correct_consumption | POST /print-jobs; GET /print-jobs/{id}; POST /print-jobs/{id}/transitions/{command}, /settlements and /corrections | Keep the request and original result under the same canonical job/operation. Represent unresolved outcome explicitly; corrections are ledger events. Restrict start/finish simulation to demo. |
| native_sync, native_apply, provider_apply, provider_delta | POST /inventory/changesets; GET /sync | Keep authoritative delta, expected revision, reset scope/access, idempotency, and tombstones; don't replace the bridge with a series of non-atomic record edits. |
| restart_confirmation, recovery, label, NFC, preheat, material check | GET /recovery; POST /recovery/cases/{id}/decisions; GET /spools/{id}/label; keep /nfc, /filament-checks and preheat endpoints under v1 | Separate health/preview reads from commands. Restore remains a protected, verified maintenance operation. HA service entry points remain for existing automations and use the same permission checks. |

Every mutating adapter translates to its existing command name and canonical payload before authorization and receipt lookup. Use body request_key and revision fields during the compatibility phase; if later also accepted as headers, reject inconsistent duplicates. A transaction checks permissions and the required revision and writes the domain change and receipt together. Equivalent routes share that receipt; payload mismatches or stale revisions return 409, malformed input 400, invalid or missing HA auth 401, and insufficient scope 403. A definitively unsupported route may fall back on the same request; a connection loss or ambiguous server response only allows bounded receipt recovery, never a new command or an automatic physical retry. Roll out typed adapters domain by domain with old/new parity checks and retain old paths until consumers and saved pending requests have been migrated.

## Test- und Freigabeplan

- Gleiche Rechte und Fehler alt/neu; gefälschte oder abweichende UUID im Body, falscher Revisionsstand, doppelte idempotente Aufrufe, Rollentyp-/Durchmesser-Konflikt, verfügbare Menge abzüglich fremder Reservierungen, Abbruch vor/nach Wechsel, Korrektur aus Messwert statt Schätzung.
- Nacheinander: reine Domänentests; echte SQLite und HTTP unter isoliertem Test-HA; altes und neues QuackSlicer gegen altes und neues HA; absichtlicher Verbindungsabbruch und Neustart während Reserve/Dispatch/Finish; Snapshot-Replay; Installer/GUI-Ablauf mit simuliertem P2S. Gezielter, beaufsichtigter physischer Test erst nach Freigabe, ohne Druck im Hintergrund.
- Rollout: Backup und Restore-Probe, neue Lesepfade parallel, v1-Writes mit Testclient, Desktop-Umschaltung per Capability, dann optionales Rollover. Nur aktivieren, wenn Bestandswerte und Aufträge nach Vergleich exakt erhalten bleiben. Rollback deaktiviert v1 am Client; laufende Rollover-Tickets vorher im neuen Server abschließen, keine automatische DB-Rückmigration.
- **Aktueller Kandidat:** v1-Aliase, Job-Übergänge read-only Vorschau und atomare manuelle Buchung zweier Rollen für beobachtete Drucke sind umgesetzt; native Job-Reservierung, Wechselerkennung, Auswerten reservierter Rollover-Versuche, Slicer-/Dashboard-Umschaltung und die produktive Abnahme sind getrennte, noch nicht freigegebene Schritte. `rollover_reservation` bleibt false.
