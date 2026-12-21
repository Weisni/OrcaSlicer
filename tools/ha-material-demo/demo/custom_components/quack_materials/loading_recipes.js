// Companion and desktop share the same server-side session and assignment receipts.
(() => {
  const name = 'quack-loading-recipes';
  if (customElements.get(name)) return;
  const esc = text => String(text ?? '').replace(/[&<>"']/g, c =>
    ({'&':'&amp;', '<':'&lt;', '>':'&gt;', '"':'&quot;', "'":'&#39;'})[c]);
  const button = (action, text, primary = false, disabled = false) =>
    `<button data-action="${action}" class="${primary ? 'primary' : ''}" ${disabled ? 'disabled' : ''}>${esc(text)}</button>`;
  const grams = mg => mg == null ? '–' : (mg / 1000).toLocaleString('de-DE', {maximumFractionDigits:1}) + ' g';
  const heading = plan => esc(plan.name) + (plan.plate ? ' · Platte ' + plan.plate : ' · Projektauswahl');
  const states = {saved:'Bereit', active:'Aktiv', paused:'Pausiert', complete:'Abgeschlossen', cancelled:'Abgebrochen'};
  const css = `
    :host{display:block;color:var(--primary-text-color);font:var(--ha-font-body-medium,14px/1.45 system-ui)}
    *{box-sizing:border-box}main{max-width:620px;margin:12px auto;padding:16px;background:var(--card-background-color);border-radius:16px;overflow-wrap:anywhere}
    h2,h3,p{margin:0 0 10px}h2{font-size:21px}h3{font-size:17px}
    small,.sub{color:var(--secondary-text-color);font-size:13px}
    button{min-height:46px;padding:10px 12px;border:1px solid var(--divider-color);border-radius:10px;background:var(--card-background-color);color:inherit;font:inherit;font-weight:550;cursor:pointer;white-space:normal}
    button:disabled{opacity:.55;cursor:default}.primary{background:var(--primary-color);color:var(--text-primary-color);border-color:transparent}
    .list{display:grid;gap:8px}.list button{text-align:left;display:flex;align-items:center;gap:10px}
    .list b{min-width:36px}.list span{flex:1}.list small{display:block}
    .actions,.rack{display:flex;gap:8px;flex-wrap:wrap;margin:12px 0}.actions button{flex:1 1 124px}
    .rack span{flex:1;min-width:40px;padding:8px 3px;text-align:center;border-radius:8px;background:var(--secondary-background-color)}
    .rack .current{outline:2px solid var(--primary-color);font-weight:700}
    .focus{display:flex;align-items:center;gap:12px;margin:16px 0}
    .slot{font-size:32px;font-weight:700;color:var(--primary-color)}
    .swatch{flex:none;width:32px;height:32px;border-radius:50%;border:1px solid var(--divider-color)}
    progress{width:100%;accent-color:var(--success-color)}.ok{color:var(--success-color)}.error{color:var(--error-color)}
    details{margin:12px 0}summary{cursor:pointer;min-height:40px;padding:10px 0}
    a{color:var(--primary-color)}@media(max-width:400px){main{margin:0;padding:12px}.focus{gap:7px}.swatch{width:24px;height:24px}}
  `;
  class LoadingRecipes extends HTMLElement {
    constructor() {
      super();
      this.attachShadow({mode:'open'});
      this.shadowRoot.addEventListener('click', event => {
        const btn = event.target.closest('button');
        if (btn && !this.busy) this.act(btn.dataset.action, btn.dataset.slot);
      });
      this.navigate = () => {
        this.recipeId = new URL(location.href).searchParams.get('recipe');
        this.current = this.slot = this.manual = this.error = null;
        this.refresh();
      };
    }
    setConfig() {}
    set hass(value) {
      const changed = this.ha?.user?.id !== value.user?.id;
      this.ha = value;
      if (changed && this.isConnected) this.navigate();
    }
    connectedCallback() {
      window.addEventListener('location-changed', this.navigate);
      window.addEventListener('popstate', this.navigate);
      this.navigate();
      this.timer = setInterval(() => {
        if (!document.hidden && !this.busy && this.recipeId) this.refresh();
      }, 3000);
    }
    disconnectedCallback() {
      clearInterval(this.timer);
      window.removeEventListener('location-changed', this.navigate);
      window.removeEventListener('popstate', this.navigate);
    }
    clientKey() {
      if (window.QuackNfc?.clientKey) return window.QuackNfc.clientKey(localStorage, this.ha.user.id, true);
      const key = 'quack:nfc:client:' + this.ha.user.id;
      let id = localStorage.getItem(key);
      if (!/^[a-f0-9]{64}$/.test(id || '')) {
        id = Array.from(crypto.getRandomValues(new Uint8Array(32)), x => x.toString(16).padStart(2,'0')).join('');
        localStorage.setItem(key, id);
      }
      return id;
    }
    async refresh(action, row) {
      if (!this.ha?.user || this.busy) return;
      const id = this.recipeId, user = this.ha.user.id;
      this.busy = true;
      if (action) this.message = 'Wird geprüft …';
      this.render();
      try {
        const data = {action:action || (id ? 'status':'list'), id, client_key:this.clientKey(), revision:this.current?.revision};
        if (row) Object.assign(data, {slot:row.slot, spool_uuid:row.spool_uuid, slot_revision:row.slot_revision});
        if (action === 'confirm') Object.assign(data,{method:this.manual ? 'Manuell':'NFC', placed:true});
        const result = await this.ha.callApi('POST','quack_materials/v1/loading-recipes',data);
        if (id !== this.recipeId || user !== this.ha.user.id) return;
        this.error = '';
        if (id) {
          this.current = result;
          if (!result.mine || action === 'confirm' || action === 'removed' ||
              (this.slot && result.rows.some(r => r.slot === this.slot && r.done))) this.slot = this.manual = null;
          if (action === 'arm') this.manual = false;
          if (action === 'disarm') this.manual = true;
          if (action === 'finish' || action === 'cancel' || action === 'pause') this.go(null);
        } else this.plans = result.recipes;
      } catch (e) {
        this.error = e.body?.error || e.error || e.message || 'HA nicht erreichbar. Bitte aktualisieren.';
      } finally {
        this.busy = false;
        this.message = '';
        if (this.isConnected && (id !== this.recipeId || user !== this.ha.user.id)) this.refresh();
        else this.render();
      }
    }
    go(id) {
      const url = new URL(location.href);
      if (id) url.searchParams.set('recipe', id); else url.searchParams.delete('recipe');
      history.replaceState(null, '', url);
      this.navigate();
    }
    selected() {
      return this.current?.rows.find(r => r.slot === this.slot && !r.done) ||
        this.current?.rows.find(r => !r.done && r.state !== 'blocked') || this.current?.rows.find(r => !r.done);
    }
    async act(action, slot) {
      const row = this.selected();
      if (action === 'view') return this.go(slot);
      if (action === 'list') return this.go(null);
      if (action === 'refresh') return this.refresh();
      if (action === 'pick') {
        if (row?.scan) await this.refresh('disarm', row);
        this.slot = slot;
        this.manual = false;
        return this.render();
      }
      if (action === 'manual') {
        this.slot = row.slot;
        if (row.scan) return this.refresh('disarm', row);
        this.manual = true;
        return this.render();
      }
      if (action === 'arm') this.slot = row.slot;
      if (action === 'cancel' && !confirm('Laderezept abbrechen? Bereits geänderte Slots bleiben erhalten.')) return;
      if (action === 'takeover' && !confirm('Die Bedienung vom anderen Gerät übernehmen?')) return;
      return this.refresh(action, row);
    }
    step(row) {
      const color = /^#[0-9a-f]{6}$/i.test(row.color) ? row.color : 'transparent';
      const unit = row.slot.startsWith('HT') ? 'AMS HT ' + row.slot.slice(2) : 'AMS ' + row.slot[0] + ' · Fach ' + row.slot.slice(1);
      const rack = this.current.slots.filter(slot => row.slot.startsWith('HT') ? slot.startsWith('HT') : slot[0] === row.slot[0]);
      let html = `<div class="rack">${rack.map(slot => '<span class="'+(slot===row.slot?'current':'')+'">'+esc(slot)+'</span>').join('')}</div>
        <div class="focus"><b class="slot">${esc(row.slot)}</b><span class="swatch" style="background:${color}"></span>
        <div><small>${esc(unit)}</small><h3>${esc(row.label)}</h3>
        <small>${grams(row.available_mg)} verfügbar · ${grams(row.estimated_mg)} benötigt</small></div></div>
        <p>${esc(row.message)}</p>`;
      if (row.clearable) return html + button('removed','Leeren Slot bestätigen',true);
      if (row.state !== 'load') return html + '<a href="/dashboard-filament/slots">Drucker &amp; Slots prüfen</a>';
      const placement = '#' + row.spool_uuid.slice(0,8) + ' in ' + row.slot + ' eingelegt';
      if (!this.manual && !row.scan)
        html += '<p>Tippe auf „NFC-Tag scannen“ und halte dein iPhone bereit. Ohne Tag kannst du die Rolle manuell bestätigen.</p>';
      if (row.scan === 'wrong') html += '<p role="alert" class="error">Falsche Rolle · ' + esc(row.scanned) + '. Bitte erneut scannen.</p>';
      if (row.scan === 'waiting' || row.scan === 'wrong') {
        html += '<ol><li>Halte die Oberkante deines entsperrten iPhones an den NFC-Tag der Rolle.</li>' +
          '<li>Tippe auf die NFC-Mitteilung, um den Code in Home Assistant zu öffnen.</li>' +
          '<li>Warte auf „NFC stimmt überein“. Lege die Rolle ein und tippe auf „' + esc(placement) + '“.</li></ol>' +
          '<p><small>Der Scan ist ab dem Start 90 Sekunden aktiv. Danach kannst du ihn erneut starten.</small></p>';
      }
      if (row.scan === 'match') html += '<p class="ok">✓ NFC stimmt überein</p>' +
        (row.present ? '<p>Tippe auf „' + esc(placement) + '“, wenn die Rolle richtig sitzt.</p>' :
          '<p>Lege die Rolle in ' + esc(row.slot) + ' ein. Sobald das AMS Filament erkennt, kannst du die Zuordnung bestätigen.</p>');
      if (this.manual || row.scan === 'match') {
        html += '<p>' + (this.manual ? 'Rollen-ID am Etikett prüfen. ' : '') +
          'Die Bestätigung ordnet die Rolle in HA zu und gleicht die Materialdaten mit dem Drucker ab.</p>';
        html += '<div class="actions">' + button('confirm', placement,true,!row.present) + '</div>';
      }
      return html + '<div class="actions">' + (row.scan ? '' : button('arm','NFC-Tag scannen', !this.manual)) +
        (this.manual ? '' : button('manual','Manuell bestätigen')) + '</div>';
    }
    render() {
      const p = this.current;
      let body = '';
      if (!this.recipeId) {
        body = '<h2>AMS-Laderezepte</h2><div class="list">' + (this.plans || []).map(r =>
          `<button data-action="view" data-slot="${esc(r.id)}"><span>${heading(r)}<small>${esc(states[r.state])} · ${esc(new Date(r.created).toLocaleString('de-DE'))}</small></span>›</button>`).join('') + '</div>';
        if (!this.plans?.length && !this.busy) body += '<p>In QuackSlicer unter „Filamente“ ein Laderezept senden.</p>';
        body += button('refresh','Aktualisieren');
      } else if (p) {
        const count = p.rows.filter(r => r.done).length;
        const row = this.selected();
        body = `<h2>${heading(p)}</h2><p>${count} von ${p.rows.length} Rollen bestätigt</p>
          <progress value="${count}" max="${p.rows.length}"></progress>`;
        if (p.state === 'active' && p.mine) {
          body += row ? this.step(row) : '<h3>✓ Belegung bestätigt</h3><p>In QuackSlicer die Platte prüfen. Kein Druck gestartet.</p>';
          body += '<div class="actions">' + (p.complete ? button('finish','Abschließen',true) : button('pause','Pausieren')) + button('cancel','Abbrechen') + '</div>';
        } else {
          if (p.state === 'active') body += button('takeover','Auf diesem Gerät übernehmen',true);
          else if (p.state === 'cancelled') body += '<p>Abgebrochen</p>';
          else if (p.state === 'complete' && p.complete) body += '<p>✓ Abgeschlossen</p>';
          else body += '<div class="actions">' + button('open',p.state === 'paused'?'Fortsetzen':'Rezept öffnen', true) + '</div>';
          body += button('list','Alle Laderezepte');
        }
        body += '<h3 style="margin-top:16px">Belegung</h3><div class="list">' + p.rows.map(r =>
          `<button data-action="pick" data-slot="${esc(r.slot)}" ${r.done || !p.mine?'disabled':''}><b>${esc(r.slot)}</b>
          <span>${esc(r.label)}<small>${r.done?'✓ ':''}${esc(r.message)}</small></span></button>`).join('') + '</div>';
      } else body = button('list','Alle Laderezepte');
      const html = '<style>' + css + '</style><main>' + (this.error ? '<p class="error" role="alert">'+esc(this.error)+'</p>':'') +
        '<div aria-live="polite">' + esc(this.message) + '</div>' + body + '</main>';
      if (this.html !== html) {
        this.shadowRoot.innerHTML = html;
        this.html = html;
      }
    }
  }
  customElements.define(name, LoadingRecipes);
})();
