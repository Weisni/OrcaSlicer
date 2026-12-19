"""Close only proven pre-start failures after continuous paired P2S idle reports."""
import json
import time
from dataclasses import dataclass

from .dispatch_review import can_discard_provider
from .native_bridge import stamp

PRE_START = frozenset((-4020, -2130, -4010, -2040, -3090, -2100, -3070))
GRACE = 15
MAX_GAP = 10


def validate_result(data):
    if set(data) == {'outcome'} and data['outcome'] in ('accepted', 'rejected', 'uncertain'):
        return
    failure = data.get('failure')
    if not (set(data) == {'outcome', 'failure'} and data['outcome'] == 'uncertain'
            and isinstance(failure, dict) and set(failure) == {'phase', 'code'}
            and failure['phase'] == 'before_start' and type(failure['code']) is int
            and failure['code'] in PRE_START):
        raise ValueError('Invalid dispatch outcome')


def idle_marker(observation, printer, now):
    diag = observation.get('telemetry_diagnostics', {})
    epoch = diag.get('idle_epoch')
    if (observation.get('printer_id') != printer or not printer
            or observation.get('status') not in ('idle', 'finish', 'failed')
            or observation.get('current_stage') != 255 or type(epoch) is not int
            or diag.get('attached') is not True or diag.get('base_valid') is not True
            or diag.get('decode_error') or observation.get('maintenance_mode') is not False):
        return None
    for field in ('status_at', 'current_stage_at'):
        value = observation.get(field)
        if type(value) not in (int, float) or not 0 <= now - value <= MAX_GAP:
            return None
    return epoch, observation['status']


@dataclass
class UploadReview:
    """One dispatch owner per paired printer. Restart loses eligibility, never the hold."""
    job: str
    printer: str
    marker: tuple
    prepared: float
    code: int = 0
    failed: float = 0

    @classmethod
    def begin(cls, job, printer, observation):
        now = time.time()
        marker = idle_marker(observation, printer, now)
        return cls(job, printer, marker, now) if marker is not None else None

    def report(self, job, data, status, observation):
        now = time.time()
        if job != self.job:
            return
        if (status != 'uncertain' or 'failure' not in data or self.code
                or not 0 <= now - self.prepared <= 1800
                or idle_marker(observation, self.printer, now) != self.marker):
            self.marker = None
            return
        self.code = data['failure']['code']
        self.failed = now

    def check(self, store, observation, read_raw):
        """Return True when the watch ends, including fail-closed cases."""
        now = time.time()
        if (not self.marker or idle_marker(observation, self.printer, now) != self.marker
                or not 0 <= now - self.prepared <= 1830):
            return True
        if not self.code or now - self.failed < GRACE:
            return False
        if now - self.failed > GRACE + MAX_GAP + 5:
            return True
        if min(observation['status_at'], observation['current_stage_at']) < self.failed + GRACE:
            return False
        with store.connection() as db:
            db.execute('BEGIN IMMEDIATE')
            job = db.execute('SELECT * FROM jobs WHERE uuid=?', (self.job,)).fetchone()
            if not job or job['state'] != 'needs_review' or not can_discard_provider(db, job):
                return True
            intent = db.execute('SELECT * FROM provider_dispatch WHERE job_uuid=?', (self.job,)).fetchone()
            if intent['status'] != 'uncertain' or intent['printer_id'] != self.printer:
                return True
            observer = db.execute("SELECT * FROM observations WHERE provider='duck-poop'").fetchone()
            if not observer or observer['job_uuid'] or observer['state'] not in ('idle', 'finish', 'failed'):
                return True
            if db.execute("""SELECT 1 FROM bridge, json_each(bridge.data,'$.tables.job_identifiers') i
                             WHERE bridge.id='native' AND json_extract(i.value,'$.job_id')=?""", (self.job,)).fetchone():
                return True
            if idle_marker(read_raw(), self.printer, time.time()) != self.marker:
                return True
            at = stamp()
            settlement = dict(outcome='failed', quality='estimated', consumption={},
                              confirmation='pre_start_failure_idle', error_code=self.code)
            db.execute("UPDATE jobs SET state='discarded',settlement=?,updated_at=? WHERE uuid=?",
                       (json.dumps(settlement, sort_keys=True), at, self.job))
            db.execute("UPDATE provider_dispatch SET status='rejected',updated_at=? WHERE job_uuid=?",
                       (at, self.job))
            if getattr(store, 'preheat', None):
                store.preheat.has_active_manual_in_transaction(db, self.printer)
            store.event(db, 'provider_upload_not_started', dict(uuid=self.job, code=self.code,
                        idle_seconds=now-self.failed, phase='before_start'))
        return True
