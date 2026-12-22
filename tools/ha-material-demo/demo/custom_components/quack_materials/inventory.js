// Central inventory UI. Optional printer assignments use the validated coordinator.
function escapeHtml(value) { return String(value ?? '').replace(/[&<>"']/g, c => ({'&':'&amp;','<':'&lt;','>':'&gt;','"':'&quot;',"'":'&#39;'}[c])); }
const rollPermissionLabels = {
  create: 'Rollen anlegen', edit: 'Rollendaten bearbeiten',
  weigh: 'Restbestand ändern', archive: 'Rollen archivieren und wiederherstellen',
};
const isRainbowColor = value => /^#[a-f0-9]{6}$/i.test(value);
const isRainbowPalette = colors => Array.isArray(colors) && colors.length>=2 && colors.length<=7 && colors.every(isRainbowColor);
function rainbowGradient(colors) {
  return isRainbowPalette(colors)
    ? `linear-gradient(90deg,${[...colors, colors[0]].join(',')})` : '';
}
function rollColorName(hex) {
  if(!/^#[a-f0-9]{6}$/i.test(hex||''))return 'Unbekannt';
  const rgb=[1,3,5].map(i=>parseInt(hex.slice(i,i+2),16)/255),max=Math.max(...rgb),min=Math.min(...rgb),delta=max-min;
  if(delta<.12)return max>.85?'Weiß':max<.2?'Schwarz':'Grau';
  const [r,g,b]=rgb;const hue=(max===r?(g-b)/delta+(g<b?6:0):max===g?(b-r)/delta+2:(r-g)/delta+4)*60;
  return hue<20||hue>=345?'Rot':hue<45?(max<.65?'Braun':'Orange'):hue<70?'Gelb':hue<170?'Grün':hue<255?'Blau':hue<290?'Violett':'Pink';
}
function rollProductName(roll) {
  if(!roll)return '';
  const quote=value=>String(value||'').trim().replace(/[.*+?^${}()|[\]\\]/g,'\\$&');
  const manufacturer=quote(roll.manufacturer),material=quote(roll.material_type);
  let product=String(roll.product||'').trim();
  if(manufacturer)product=product.replace(new RegExp('^'+manufacturer+'(?=\\s|$)','i'),'').trim();
  if(material)product=product.replace(new RegExp('(^|\\s)'+material+'(?=\\s|$)','i'),' ').replace(/\s+/g,' ').trim();
  return product||String(roll.color_name||'').trim()||rollColorName(roll.color);
}
function rollDisplayName(roll) {
  return roll?[roll.manufacturer,roll.material_type,rollProductName(roll)].map(s=>String(s||'').trim()).filter(Boolean).join(' '):'';
}
function materialProfileLabel(roll) { return roll.material_preset || `Standard ${roll.material_type} (bei Quack-Synchronisierung ausgewählt)`; }
const uuidPattern = /^[0-9a-f]{8}-[0-9a-f]{4}-[0-9a-f]{4}-[0-9a-f]{4}-[0-9a-f]{12}$/i;
function decodeSpool(value) {
  let text = String(value).trim();
  if (text.startsWith('quackslicer://spool/')) text = text.slice(20);
  else if (text.startsWith('homeassistant://')) {
    const url=new URL(text);
    if (url.host!=='navigate' || url.pathname!=='/dashboard-filament/rolls') throw Error('Ungültiger Rollenlink');
    text=url.searchParams.get('spool') || '';
  }
  else if (/^https?:\/\//.test(text)) text = new URL(text).searchParams.get('spool') || '';
  if (!uuidPattern.test(text)) throw Error('Ungültige Rollen-UUID oder QR-Link');
  return text.toLowerCase();
}
function gramsToMg(value) {
  const text = String(value).trim().replace(',', '.');
  if (!/^\d+(\.\d{1,3})?$/.test(text)) throw Error('Nichtnegative Grammzahl mit höchstens drei Nachkommastellen eingeben');
  const amount = Math.round(Number(text)*1000);
  if (!Number.isSafeInteger(amount) || amount > 1e10) throw Error('Gewicht liegt außerhalb des zulässigen Bereichs');
  return amount;
}
function costDecimal(value,places,maximum) {
  const text=String(value).trim().replace(',','.');
  if(!new RegExp('^\\d+(\\.\\d{1,'+places+'})?$').test(text))throw Error('Nichtnegative Dezimalzahl mit höchstens '+places+' Nachkommastellen eingeben');
  const [whole,fraction='']=text.split('.');
  const amount=Number(whole)*10**places+Number(fraction.padEnd(places,'0'));
  if(!Number.isSafeInteger(amount)||amount>maximum)throw Error('Wert liegt außerhalb des zulässigen Bereichs');
  return amount;
}
function newRequestId() {
  if (typeof crypto.randomUUID==='function') return crypto.randomUUID();
  const bytes=crypto.getRandomValues(new Uint8Array(16));bytes[6]=(bytes[6]&15)|64;bytes[8]=(bytes[8]&63)|128;
  const hex=Array.from(bytes,b=>b.toString(16).padStart(2,'0')).join('');
  return `${hex.slice(0,8)}-${hex.slice(8,12)}-${hex.slice(12,16)}-${hex.slice(16,20)}-${hex.slice(20)}`;
}

function orderComponentUrl(value, allowBareHost=false) {
  let link=String(value||'').trim();
  if(allowBareHost&&/^[^\s:/]+\.[^\s/]+(?:\/|$)/.test(link))link='https://'+link;
  if(!/^https?:\/\//i.test(link)||/[\s\\\x00-\x1f\x7f]/.test(link))return '';
  try {
    const url=new URL(link);
    return url.hostname&&!url.username&&!url.password?link:'';
  } catch (_) { return ''; }
}

function orderSketchPath(stroke) {
  const points=stroke.map(([x,y])=>[Number(x),Number(y)].join(' '));
  return `M${points[0]} L${(points.length===1?points:points.slice(1)).join(' L')}`;
}

const ORDER_INTAKE_CSS=`
.order-component{margin:8px 0;padding:0 12px 8px;border:1px solid var(--workspace-border);border-radius:8px}
.order-component-head{display:flex;align-items:end;gap:8px}.order-component-head label{flex:1;min-width:0}
.order-component-head button{margin-bottom:12px}.order-component details[open] summary{margin-bottom:8px}
.order-intake-controls{display:flex;flex-wrap:wrap;gap:8px}.order-intake-sketch{margin-top:12px}
.order-sketch{display:block;width:100%;max-width:620px;aspect-ratio:2;color:#18212b;background:#fff;border:1px solid var(--workspace-border);border-radius:8px;margin:8px 0}
.order-sketch-input{touch-action:none;user-select:none;cursor:crosshair}.order-intake-notes{white-space:pre-wrap;overflow-wrap:anywhere}
.order-intake-components{padding-left:22px;overflow-wrap:anywhere}.order-intake-components li{margin:8px 0}
.order-intake-components strong,.order-intake-components a{display:block}.order-intake-components h4{margin:0 0 4px}
.order-reminder-row{margin:12px 0;padding:10px 12px;border:1px solid var(--workspace-border);border-radius:8px;min-width:0}
.order-reminder-grid{display:grid;grid-template-columns:repeat(auto-fit,minmax(130px,1fr));gap:0 12px}
.order-reminder-weekdays{display:flex;flex-wrap:wrap;gap:8px;border:0;padding:0;margin:6px 0}
.order-reminder-weekdays label{display:flex;align-items:center;gap:4px;padding:4px;margin:0;font-size:14px}
.order-reminder-weekdays[hidden],.order-reminder-grid [hidden]{display:none}
.order-personal-reminder{border:0;margin:0;padding:0;min-width:0}
`;

const WORKSPACE_ASYNC_CSS=`
.workspace-window{overflow:auto;max-height:min(67vh,760px)}
.workspace-window>.scroll{overflow:visible}.workspace-window thead{position:sticky;top:0;background:var(--workspace-panel);z-index:1}
.workspace-skeleton{display:block;width:min(180px,80%);height:13px;border-radius:4px;background:var(--workspace-border)}
.workspace-more{min-height:44px;padding:8px;display:flex;align-items:center;gap:8px}

`;

const CONSUMPTION_BASE_CSS=`
.filament-properties{margin:12px 0}.filament-properties dl{display:grid;grid-template-columns:repeat(auto-fit,minmax(150px,1fr));gap:8px;margin:0}.filament-properties dt{font-size:12px;color:var(--secondary-text-color,#b0bbc6)}.filament-properties dd{margin:4px 0 0;overflow-wrap:anywhere}
.filament-palette{display:flex;flex-wrap:wrap;gap:4px 10px}.filament-palette .swatch{margin-right:3px}
.sheet [data-new-trait][hidden],.sheet [data-trait-delete][hidden]{display:none}
.qcc-filters,.qcc-kpis,.qcc-main,.qcc-secondary{display:grid;gap:12px}
.qcc-filters{grid-template-columns:repeat(6,minmax(0,1fr));align-items:start;border:1px solid var(--workspace-border);border-radius:11px;padding:3px 12px;margin:12px 0;background:var(--workspace-panel)}
.qcc-filters input,.qcc-filters select{min-width:0}
.qcc-filter-menu{position:relative;min-width:0;margin:8px 0;color:var(--secondary-text-color,#b0bbc6);font-size:12px}
.qcc-filter-menu summary{min-height:44px;margin-top:5px;padding:8px 10px;justify-content:space-between;list-style:none;border:1px solid var(--workspace-border);border-radius:8px;color:var(--primary-text-color,#e6edf3);font-size:14px}
.qcc-filter-menu summary::-webkit-details-marker{display:none}
.qcc-filter-menu summary::after{content:'⌄';flex-shrink:0}
.qcc-filter-menu[open] summary::after{content:'⌃'}
.qcc-filter-menu [data-choice-caption]{overflow:hidden;text-overflow:ellipsis;white-space:nowrap}
.qcc-filter-options{margin-top:4px;padding:8px;background:var(--workspace-panel);border:1px solid var(--workspace-border);border-radius:8px;color:var(--primary-text-color,#e6edf3)}
.qcc-filter-options button{width:100%;padding:7px;min-height:36px;font-size:12px}
.qcc-filter-options [data-choice-options]{max-height:min(45vh,280px);overflow:auto;overscroll-behavior:contain}
.qcc-filter-options fieldset{margin:8px 0 0;padding:0;border:0;min-width:0}
.qcc-filter-options legend{margin:0 0 3px;padding:0;font-weight:650}
.qcc-filter-options label{display:flex;align-items:center;gap:6px;min-height:34px;margin:0;color:inherit;padding:5px 3px;overflow-wrap:anywhere;cursor:pointer}
.qcc-filter-options label:hover{background:color-mix(in srgb,var(--workspace-accent) 15%,transparent)}
.qcc-filter-options input[type=checkbox]{width:17px;height:17px;min-height:0;margin:0;flex-shrink:0;accent-color:var(--workspace-accent)}
.qcc-filter-options .swatch{flex-shrink:0;width:11px;height:11px;margin:0}
.qcc-group-toolbar{display:flex;justify-content:flex-end;margin-top:8px}
.qcc-group-toolbar[hidden]{display:none}
.qcc-group-rolls{max-height:250px;overflow:auto;overscroll-behavior:contain;border:1px solid var(--workspace-border);border-radius:8px;padding:8px}
.qcc-group-rolls label{display:flex;align-items:center;gap:8px;margin:0;padding:7px;min-height:34px;overflow-wrap:anywhere}
.qcc-group-rolls label[hidden],.qcc-group-range[hidden],.qcc-group-range>div[hidden]{display:none}
.qcc-group-rolls input{flex-shrink:0}
.qcc-range-fields{display:grid;grid-template-columns:repeat(2,minmax(0,1fr));gap:0 10px}
.qcc-kpis{grid-template-columns:repeat(4,minmax(0,1fr));margin:12px 0}
.qcc-kpis>div,.qcc-panel{background:var(--workspace-panel);border:1px solid var(--workspace-border);border-radius:12px;min-width:0;padding:14px 16px}
.qcc-kpis small{margin:0 0 3px}.qcc-kpis strong{font-size:clamp(18px,2.1vw,27px);line-height:1.24;font-variant-numeric:tabular-nums}.qcc-kpis>div:first-child strong{color:var(--workspace-accent)}
.qcc-main{grid-template-columns:minmax(0,2.55fr) minmax(252px,1fr)}
.qcc-secondary{grid-template-columns:1fr 1fr;margin-top:12px}
.qcc-empty{display:grid;place-items:center;min-height:120px;color:var(--secondary-text-color,#b0bbc6);text-align:center;padding:8px}
.qcc-frame-skeleton{min-height:170px;margin-top:12px;border-bottom:1px solid var(--workspace-border);display:flex;align-items:end;justify-content:space-around;gap:8px;padding:0 10px}
.qcc-placeholder{background:var(--workspace-border);border-radius:5px;display:block;min-height:11px;animation:qcc-pulse 1.6s ease-in-out infinite alternate}
.qcc-kpis .qcc-placeholder{width:56%;height:28px;margin-top:6px}
.qcc-frame-skeleton .qcc-placeholder{width:12%;height:var(--h);border-radius:5px 5px 0 0}
.qcc-controls-skeleton{height:36px;margin:12px 0;width:95%}
.qcc-drill-skeleton .qcc-placeholder{height:13px;width:78%;margin:16px 0}
.qcc-secondary .qcc-frame-skeleton{min-height:110px}
@keyframes qcc-pulse{to{opacity:.5}}
@media(prefers-reduced-motion:reduce){.qcc-placeholder{animation:none}}
@media(max-width:1000px){.qcc-main{grid-template-columns:1fr}.qcc-filters{grid-template-columns:repeat(3,minmax(0,1fr));align-items:start}.qcc-filter-options{position:static;margin-top:4px;box-shadow:none}}
@media(max-width:620px){.qcc-filters,.qcc-kpis{grid-template-columns:repeat(2,minmax(0,1fr));gap:7px}.qcc-kpis>div,.qcc-panel{padding:10px 11px}.qcc-secondary{grid-template-columns:1fr}}
`;
const FILAMENT_FILTERS=[['color_type','Farbtyp'],['finish','Oberfläche'],['effect','Optik / Effekt'],['filler','Füllstoff']];
const CONSUMPTION_SKELETON = `<div role="status" aria-label="Verbrauch wird geladen">
<section class="qcc-kpis">${['Gebuchtes Material','Drucke','Kundenaufträge','Median je Kundenauftrag'].map(label=>`<div><small>${label}</small><span class="qcc-placeholder" aria-hidden="true"></span></div>`).join('')}</section>
<div class="qcc-main"><section class="qcc-panel"><h3>Verbrauch nach Filament</h3><span class="qcc-placeholder qcc-controls-skeleton" aria-hidden="true"></span>
<div class="qcc-frame-skeleton" aria-hidden="true">${[63,77,46,54,30,39].map(height=>`<span class="qcc-placeholder" style="--h:${height*1.7}px"></span>`).join('')}</div></section>
<section class="qcc-panel qcc-drill-skeleton"><h3>Drucke &amp; Kundenaufträge</h3>${'<span class="qcc-placeholder" aria-hidden="true"></span>'.repeat(5)}</section></div>
<div class="qcc-secondary">${['Verbrauch im Zeitverlauf','Typischer Verbrauch'].map(heading=>`<section class="qcc-panel"><h3>${heading}</h3><div class="qcc-frame-skeleton" aria-hidden="true">${[53,70,44,59].map(height=>`<span class="qcc-placeholder" style="--h:${height}px"></span>`).join('')}</div></section>`).join('')}</div></div>`;

const ORDER_STATUSES=['draft','active','completed','cancelled'];
const WORKSPACE_COLUMNS={orders:[['Auftrag','name'],['Kunde','customer'],['Status','status'],['Angebot','quote'],['Berechnet (netto)','net'],['Aktionen','']],
  customers:[['Kunde','name'],['Kontakt',''],['Offene Aufträge',''],['Aktionen','']],
  prints:[['Druck','name'],['Zeit','date'],['Status','status'],['Verbrauch','available'],['Auftrag / Kunde','customer'],['Aktionen','']],
  history:[['Zeit','date'],['Rolle','name'],['Änderung','amount'],['Grund / Druck','']]};

var WORKSPACE_CSS=":host{display:block;color:var(--primary-text-color,#e6edf3);font:15px var(--primary-font-family,system-ui);--workspace-border:var(--divider-color,#34404c);--workspace-panel:var(--ha-card-background,var(--card-background-color,#1d242d));--workspace-accent:var(--primary-color,#70d6f2)}\n*{box-sizing:border-box}article{padding:clamp(10px,2vw,24px);background:var(--primary-background-color,#11161d);max-width:1600px;margin:auto}h1{font-size:28px;margin:3px 0 0}h2{font-size:22px}h3{font-size:18px;margin:0 0 12px}.workspace-header,.header-actions,.toolbar,.pagination,.roll-actions,.detail-actions{display:flex;align-items:center;gap:8px}.workspace-header,.pagination{justify-content:space-between}.header-actions{flex-wrap:wrap}button,a.roll-action,summary{cursor:pointer;color:inherit}button,a.roll-action{background:var(--workspace-panel);border:1px solid var(--workspace-border);border-radius:10px;margin:0;padding:10px;font:inherit}button:hover,a.roll-action:hover{border-color:var(--workspace-accent);color:var(--workspace-accent)}button:disabled{opacity:.4;cursor:default}.roll-action{min-width:44px;min-height:44px;display:inline-flex;align-items:center;justify-content:center;padding:9px;text-decoration:none}.roll-action ha-icon{--mdc-icon-size:22px}.roll-action ha-icon:not(:defined){display:none}.roll-action ha-icon:defined+.icon-fallback{display:none}button:focus-visible,input:focus-visible,select:focus-visible,a:focus-visible,summary:focus-visible{outline:3px solid var(--workspace-accent);outline-offset:2px}.toolbar{margin-top:10px}.search-label{flex:1;max-width:600px}input,select,textarea{width:100%;background:var(--workspace-panel);color:inherit;border:1px solid var(--workspace-border);border-radius:8px;padding:10px;font:inherit;min-height:44px}label{display:block;font-size:12px;color:var(--secondary-text-color,#b0bbc6);margin:8px 0}label>input,label>select,label>textarea{margin-top:5px;font-size:14px}.filters,.scan-tools{border:1px solid var(--workspace-border);border-radius:12px;padding:12px 16px;margin:12px 0;background:var(--workspace-panel)}summary{display:flex;align-items:center;gap:8px;min-height:30px}.filter-grid{display:grid;grid-template-columns:repeat(auto-fit,minmax(170px,1fr));gap:0 16px}.sorting{display:flex;gap:12px;justify-content:flex-end;flex-wrap:wrap}.sorting label{max-width:220px}.scroll{overflow:auto;border:1px solid var(--workspace-border);border-radius:16px;background:var(--workspace-panel);margin-top:8px}table{width:100%;border-collapse:collapse}td,th{text-align:left;padding:14px 16px;border-bottom:1px solid var(--workspace-border);vertical-align:middle}th{font-size:12px;color:var(--secondary-text-color,#b0bbc6)}th .sort-head{padding:0;min-height:36px;border:0;background:transparent;text-align:left;font-size:inherit}.workspace-table tr:last-child td{border-bottom:0}.workspace-table td{max-width:340px;overflow-wrap:anywhere}small,.muted,.note{color:var(--secondary-text-color,#b0bbc6)}small{display:block;font-size:12px;line-height:1.5;margin:5px 0;overflow-wrap:anywhere}.swatch{display:inline-block;width:16px;height:16px;border:1px solid var(--workspace-border);border-radius:50%;margin-right:8px;vertical-align:middle}.badge{display:inline-block;border:1px solid var(--workspace-border);border-radius:20px;padding:5px 9px;font-size:12px}.status{color:var(--warning-color,#ffcf6c);font-size:13px}.status:empty{display:none}.warn{color:var(--warning-color,#ffcf6c)}.pagination{font-size:13px;color:var(--secondary-text-color,#b0bbc6);margin:14px 0}.pagination>div{display:flex;gap:6px}.slot-grid{display:grid;grid-template-columns:repeat(auto-fit,minmax(230px,1fr));gap:14px;margin:20px 0}.slot-card{background:var(--workspace-panel);border:1px solid var(--workspace-border);border-radius:18px;padding:20px}.slot-card>button{margin-right:6px}.tools{position:relative}.tools>summary{border:1px solid var(--workspace-border);border-radius:10px;padding:9px;min-height:44px;list-style:none;background:var(--workspace-panel)}.tools>div{position:absolute;right:0;top:48px;z-index:2;padding:10px;display:flex;gap:8px;border:1px solid var(--workspace-border);border-radius:12px;background:var(--workspace-panel)}.editor{position:fixed;inset:0;z-index:1000;background:#0009;display:grid;place-items:center;padding:16px}.sheet{background:var(--workspace-panel);border:1px solid var(--workspace-border);border-radius:18px;padding:24px;width:100%;max-width:680px;max-height:90vh;overflow:auto}.sheet.wide{max-width:1100px}.sheet img{width:240px;height:240px;background:white}.sheet textarea{min-height:90px}.sheet input[type=checkbox]{width:auto;min-height:0}.sheet>button{margin:12px 8px 0 0}.sheet label{margin:12px 0}.form-error,.sheet-error{color:var(--error-color,#ffb3b3)}.notice{border:1px solid var(--workspace-accent);border-radius:12px;padding:14px;margin:12px 0}code{overflow-wrap:anywhere}.sheet iframe{max-width:100%}.detail-actions{flex-wrap:wrap;margin:16px 0}\n@media(max-width:700px){article{padding:12px}h1{font-size:24px}.workspace-header{align-items:flex-start}.header-actions{gap:5px}.workspace-table table,.workspace-table tbody,.workspace-table tr,.workspace-table td{display:block}.workspace-table thead{display:none}.workspace-table tr{padding:12px 16px;border-bottom:1px solid var(--workspace-border)}.workspace-table tr:last-child{border-bottom:0}.workspace-table td{max-width:none;padding:7px 0;border:0}.workspace-table td:before{content:attr(data-label);display:block;color:var(--secondary-text-color,#b0bbc6);font-size:11px;margin-bottom:3px}.sorting{justify-content:flex-start;gap:8px}.sorting label{flex:1;min-width:90px}.filter-grid{grid-template-columns:repeat(2,minmax(0,1fr));gap:0 10px}.toolbar .search-label{min-width:0}.sheet{padding:18px}.slot-grid{grid-template-columns:1fr}.pagination{gap:8px;align-items:flex-start}.header-actions .roll-action,.tools>summary{min-width:44px}.workspace-header small{max-width:160px}.tools>div{max-width:250px}.roll-actions{flex-wrap:wrap}}\n\n.label-status{display:inline-flex;align-items:center;gap:3px;margin-right:10px;font-size:12px}.label-status ha-icon{--mdc-icon-size:16px}.label-status.confirmed{color:var(--success-color,#83db9d)}\n\n.roll-list{display:grid;gap:8px;margin-top:12px}.roll-card{border:1px solid var(--workspace-border);border-radius:14px;background:var(--workspace-panel);overflow:hidden}.roll-summary{display:grid;grid-template-columns:58px minmax(0,1fr) 24px;gap:12px;padding:12px 16px;list-style:none;min-height:100px}.roll-summary::-webkit-details-marker{display:none}.roll-identity{min-width:0;display:grid;gap:5px}.roll-brand{display:flex;align-items:center;justify-content:space-between;gap:8px;color:var(--secondary-text-color,#b0bbc6);font-size:12px;line-height:16px}.roll-material{color:var(--primary-text-color,#e6edf3);font-size:11px;border:1px solid var(--workspace-border);border-radius:6px;padding:1px 6px;flex-shrink:0}.roll-product{display:block;overflow:hidden;text-overflow:ellipsis;white-space:nowrap;font-size:15px;line-height:20px}.roll-quick{display:flex;align-items:center;gap:12px;font-size:12px;line-height:18px;min-width:0}.roll-remaining{font-weight:650;font-variant-numeric:tabular-nums;white-space:nowrap}.roll-slot{color:var(--workspace-accent);font-weight:650;white-space:nowrap}.roll-quick .label-status{margin:0;white-space:nowrap}.roll-chevron{font-size:24px;color:var(--secondary-text-color,#b0bbc6);transition:transform .12s}.roll-card[open] .roll-chevron{transform:rotate(180deg)}.spool-gauge{position:relative;display:block;width:56px;height:70px;align-self:center}.spool-gauge svg{width:56px;height:56px;display:block}.spool-rim{fill:none;stroke:var(--workspace-border);stroke-width:2}.spool-track{fill:none;stroke:var(--workspace-border);stroke-width:10}.spool-fill{fill:none;stroke-width:10}.spool-hub{fill:var(--workspace-panel);stroke:var(--secondary-text-color,#b0bbc6);stroke-width:2}.spool-percent{position:absolute;bottom:0;left:0;width:100%;text-align:center;color:var(--secondary-text-color,#b0bbc6);font-size:10px;line-height:12px;font-variant-numeric:tabular-nums}.roll-expanded{border-top:1px solid var(--workspace-border);padding:12px 16px}.roll-expanded dl{display:grid;grid-template-columns:repeat(2,minmax(0,1fr));gap:12px 20px;margin:0}.roll-expanded dt{color:var(--secondary-text-color,#b0bbc6);font-size:11px;margin:0 0 4px}.roll-expanded dd{margin:0;font-size:13px;overflow-wrap:anywhere}.roll-expanded .detail-actions{margin:14px 0 0}.order-status{display:inline-flex;gap:6px;align-items:center;font-size:12px;line-height:20px;white-space:nowrap;margin-right:8px}.order-status ha-icon{--mdc-icon-size:19px}.order-status-draft,.order-status-unknown{color:var(--secondary-text-color,#a9b5c2)}.order-status-active{color:var(--workspace-accent)}.order-status-completed{color:var(--success-color,#83db9d)}.order-status-cancelled{color:var(--error-color,#ff9292)}.order-status-archived{color:var(--secondary-text-color,#a9b5c2)}.sheet.wide{padding:0;display:flex;flex-direction:column;overflow:hidden;max-height:90dvh}.sheet-header{display:flex;align-items:center;justify-content:space-between;gap:16px;flex-shrink:0;padding:14px 20px;border-bottom:1px solid var(--workspace-border);background:var(--workspace-panel)}.sheet-header h2{font-size:20px;margin:0;overflow-wrap:anywhere;min-width:0}.sheet-header [data-close]{flex-shrink:0;align-self:flex-start}.sheet-body{overflow:auto;min-height:0;overscroll-behavior:contain;padding:16px 24px 24px}.sheet-header+.sheet-body .detail-actions{margin-top:12px}\n@media(max-width:700px){.roll-summary{padding:10px 12px;gap:10px;min-height:98px;grid-template-columns:56px minmax(0,1fr) 18px}.roll-quick{gap:10px}.roll-expanded dl{gap:12px}.sheet-header{padding:12px 14px}.sheet-body{padding:12px 16px 20px}.sorting label{min-width:0;font-size:11px}.sorting select{padding:8px;font-size:12px}.workspace-header small{max-width:none}.roll-brand{overflow:hidden}.roll-list{gap:7px}}\n@media(min-width:1050px){.roll-list{grid-template-columns:repeat(2,minmax(0,1fr));align-items:start}}\n.roll-quick{flex-wrap:wrap;row-gap:3px}.roll-brand{flex-wrap:wrap;row-gap:3px}\n";

class QuackInventoryCard extends HTMLElement {
  constructor() { super(); this.attachShadow({mode:'open'}); this.view='rolls'; this.query=''; this.message=''; }

  set hass(value) {
    const changed = this._hass?.user?.id !== value?.user?.id;
    this._hass = value;
    if (changed) {
      this.query = this.workspaceState().query;
      this.routeIntent?.();
    }
    window.QuackNfc?.controller?.attach(this);
    if (!this.data && !this.loading) this.refresh();
  }
  getCardSize() { return 10; }
  connectedCallback() {
    this.render();
    this.routeIntent = () => { void this.processQrIntent(); };
    window.addEventListener('location-changed', this.routeIntent);
    window.addEventListener('popstate', this.routeIntent);
    if (this._hass || ['localhost','127.0.0.1'].includes(location.hostname)) this.refresh();
    this.timer=setInterval(()=>{if (!this.editing && !this.busy) this.refresh();},10000);
  }
  disconnectedCallback() {
    this.listObserver?.disconnect();
    this.colorPicker?.close();
    this.hideFilamentCheck();
    clearInterval(this.timer);
    window.removeEventListener('location-changed', this.routeIntent);
    window.removeEventListener('popstate', this.routeIntent);
    window.QuackNfc?.controller?.detach(this);
  }
  async api(path, body) {
    if (this._hass) return this._hass.callApi(body ? 'POST' : 'GET', 'quack_materials/'+path, body);
    const r=await fetch('/api/quack_materials/'+path, body ? {method:'POST',headers:{'Content-Type':'application/json'},body:JSON.stringify(body)} : {});
    const result=await r.json(); if (!r.ok) throw Object.assign(Error(result.error || 'Anfrage fehlgeschlagen'),{status:r.status,body:result}); return result;
  }
  error(e) { return e?.body?.message || e?.body?.error || e?.message || 'Anfrage fehlgeschlagen'; }
  async refresh() {
    const view=this.view;
    if(this.loadingView===view)return;
    this.loadingView=view;
    this.loading=true;
    try {
      if(view==='consumption')return await this.loadConsumption();
      let data;
      try {data=await this.api('workspace/data?view='+encodeURIComponent(view));}
      catch(error){
        if(this.httpStatus(error)!==404)throw error;
        data=await this.api('inventory');
      }
      if(this.view!==view)return;
      this.data=data;
      this.online=true;
      if(!this.editing)this.render();
      void this.loadWorkspaceExtras(view,data.revision);
      if(!this.editing&&!this.busy){void this.processRestartIntent();void this.processOrderIntent();void this.resumeOrderStatuses();}
    }
    catch(e) { if(this.view===view){this.online=false;this.message=this.error(e);if(!this.editing)this.render();} }
    finally { if(this.loadingView===view){this.loadingView=null;this.loading=false;} }
  }
  httpStatus(error) { return error?.status||error?.status_code||error?.statusCode||error?.body?.status_code; }
  async loadWorkspaceExtras(view, revision) {
    const render=()=>{if(this.view===view&&!this.editing)this.render();};
    if(['rolls','slots'].includes(view)&&window.QuackNfc?.request&&this._hass?.user?.is_admin){
      try {this.labelStatus=(await window.QuackNfc.request('labels')).labels;this.labelStatusError='';}
      catch (_) {this.labelStatusError='Etikettenstatus derzeit nicht erreichbar';}
      render();
    }
    if(!['orders','costs'].includes(view)||this.accounting?.revision===revision)return;
    try {
      const costs=await this.api('accounting?list=orders');
      if(this.view!==view||this.data?.revision!==revision)return;
      this.accounting=costs.revision===revision?costs:null;
      this.accountingError=costs.revision===revision?'':'Der Bestandsstand hat sich geändert. Kosten werden erneut geladen.';
    } catch (error) {
      if(this.view!==view||this.data?.revision!==revision)return;
      this.accountingError='Kosten derzeit nicht verfügbar';
    }
    render();
  }
  consumptionFilters() {
    return this.workspaceState('consumption').filters;
  }
  consumptionSelections(key) {
    const stored=this.consumptionFilters()[key];
    return Array.isArray(stored)?stored:stored?[stored]:[];
  }
  consumptionSettings() {
    const state=this.workspaceState('consumption');
    state.chart??={...this.consumptionCharts.defaults};
    if(!state.chart.filamentGrouping){
      Object.assign(state.chart,{filamentGrouping:true,group:'filament',groupKey:null,tonesOpen:false,printList:false});
      this.rememberWorkspace();
    }
    return state.chart;
  }
  async loadConsumption() {
    const filters=this.consumptionFilters();
    const params=new URLSearchParams();
    for(const key of ['from','to'])if(filters[key])params.set(key,filters[key]);
    for(const key of ['material','color','family','palette','roll','quality',...FILAMENT_FILTERS.map(([field])=>field)]){
      const selected=this.consumptionSelections(key);
      for(const value of [...selected].sort())if(key!=='family'||uuidPattern.test(value))params.append(key,value);
    }
    const key=params.toString(),token=Symbol();
    const visibleLoading=!this.consumption||key!==this.consumptionKey;
    this.consumptionRequest=token;
    this.consumptionError='';
    this.consumptionLoading=visibleLoading;
    if(visibleLoading)this.updateConsumption();
    try {
      if(filters.from&&filters.to&&filters.from>filters.to)throw Error('Das Enddatum liegt vor dem Startdatum.');
      this.consumptionImport??=import('/quack-materials/consumption_charts.js?v=20261212.4')
        .catch(error=>{this.consumptionImport=null;throw error;});
      const [charts,report]=await Promise.all([
        this.consumptionImport,
        this.api('workspace/consumption'+(key?'?'+key:''))
      ]);
      if(this.view!=='consumption'||this.consumptionRequest!==token)return;
      const signature=JSON.stringify(report);
      const changed=visibleLoading||this.consumptionSignature!==signature||this.consumptionFailed;
      this.consumptionCharts=charts;
      this.consumption=report;
      this.consumptionKey=key;
      this.consumptionSignature=signature;
      this.consumptionFailed=false;
      this.consumptionLoading=false;
      this.online=true;
      if(changed)this.updateConsumption();
    }catch(error){
      if(this.view!=='consumption'||this.consumptionRequest!==token)return;
      this.consumptionError=this.error(error);
      this.consumptionFailed=true;
      this.consumptionLoading=false;
      this.updateConsumption();
    }
  }
  consumptionMenuOptions(menuKey) {
    const data=this.consumption?.filters||{};
    const entries={
      family:Array.isArray(data.families)?data.families:[],
      color:(data.color||[]).map(value=>[value,value]),
      palette:(data.palette||[]).map(value=>[value,`Enthält ${value}`]),
      material:(data.material||[]).map(value=>[value,value]),
      roll:[...(data.roll||[])].sort((a,b)=>a[1].localeCompare(b[1],'de')),
      quality:[['measured','Gewogen'],['estimated','Geschätzt'],['unknown','Unbekannte Qualität']]
    };
    const e=escapeHtml;
    const sections={family:'Eigene Farbfamilien',color:'Einzelne Farbtöne',palette:'Enthaltene Verlaufstöne'};
    return (menuKey==='color'?Object.keys(sections):[menuKey]).map(key=>{
      const options=new Map(entries[key]||data[key]||[]);
      for(const value of this.consumptionSelections(key))if(!options.has(value)&&(key!=='family'||uuidPattern.test(value)))options.set(value,value);
      if(!options.size)return '';
      const choices=[...options].map(([value,label])=>`<label><input type="checkbox" data-choice="${key}" value="${e(value)}">${['color','palette'].includes(key)&&isRainbowColor(value)?`<span class="swatch" style="background:${value}" aria-hidden="true"></span>`:''}<span>${e(label)}</span></label>`).join('');
      return menuKey==='color'?`<fieldset><legend>${sections[key]}</legend>${choices}</fieldset>`:choices;
    }).join('')||'<small>Keine Optionen im Zeitraum</small>';
  }
  syncConsumptionMenus() {
    const manage=this.shadowRoot.querySelector('[data-consumption-manage]');
    if(manage){manage.parentElement.hidden=!this._hass?.user?.is_admin;manage.disabled=!this.consumptionCharts;}
    for(const menu of this.shadowRoot.querySelectorAll('[data-consumption-menu]')){
      const options=menu.querySelector('[data-choice-options]');
      const markup=this.consumptionMenuOptions(menu.dataset.consumptionMenu);
      if(options.choiceMarkup!==markup){options.innerHTML=markup;options.choiceMarkup=markup;}
      const selections=[];
      for(const choice of options.querySelectorAll('[data-choice]')){
        choice.checked=this.consumptionSelections(choice.dataset.choice).includes(choice.value);
        if(choice.checked)selections.push(choice.parentElement.textContent.trim());
      }
      const caption=selections.length>1?`${selections.length} ausgewählt`:selections[0]||'Alle';
      menu.querySelector('[data-choice-caption]').textContent=caption;
      menu.querySelector('summary').setAttribute('aria-label',`${menu.dataset.choiceLabel}, ${caption}`);
      menu.querySelector('[data-clear-choices]').disabled=!selections.length;
      for(const select of menu.querySelectorAll('[data-select-choices]')){
        select.disabled=!options.querySelector(`[data-choice="${select.dataset.selectChoices}"]`);
      }
    }
  }
  renderConsumption() {
    const f=this.consumptionFilters();
    const selectAll=(key,label)=>`<button type="button" data-select-choices="${key}">${label}</button>`;
    const select=(key,label)=>`<div class="qcc-filter-menu"><span>${label}</span><details data-consumption-menu="${key}" data-choice-label="${label}">
      <summary><span data-choice-caption>Alle</span></summary><div class="qcc-filter-options">
      ${key==='color'?selectAll('color','Alle Farbtöne auswählen')+selectAll('family','Alle Farbfamilien auswählen')+selectAll('palette','Alle Verlaufstöne auswählen'):selectAll(key,'Alle auswählen')}
      <button type="button" data-clear-choices>Auswahl zurücksetzen</button><div data-choice-options></div></div></details></div>`;
    const manage='<div class="qcc-group-toolbar" hidden><button type="button" data-consumption-manage>Gruppen verwalten</button></div>';
    return `<section class="qcc">${manage}<div class="qcc-filters" aria-label="Filter für alle Verbrauchsdiagramme">
      <label>Von<input type="date" data-consumption="from" value="${escapeHtml(f.from||'')}"></label>
      <label>Bis<input type="date" data-consumption="to" value="${escapeHtml(f.to||'')}"></label>
      ${select('material','Material')}${select('color','Farbe')}${select('roll','Rolle')}${select('quality','Buchungsqualität')}
      ${FILAMENT_FILTERS.map(([key,label])=>select(key,label)).join('')}
      </div><div data-consumption-panel aria-busy="${this.consumptionWaiting()}">${this.consumptionPanelContent()}</div></section>`;
  }
  bindConsumptionFilters() {
    const form=this.shadowRoot.querySelector('.qcc-filters');
    const manage=this.shadowRoot.querySelector('[data-consumption-manage]');
    if(manage)manage.onclick=async()=>{
      manage.disabled=true;
      try {await this.openConsumptionGroups();}
      catch(error){this.message=this.error(error);this.render();}
      finally {manage.disabled=false;}
    };
    const menus=[...form.querySelectorAll('[data-consumption-menu]')];
    const apply=()=>{this.rememberWorkspace();void this.loadConsumption();};
    form.onchange=({target})=>{
      const filters=this.consumptionFilters();
      if(target.dataset.consumption){filters[target.dataset.consumption]=target.value;}
      else if(target.dataset.choice){
        const key=target.dataset.choice, selected=new Set(this.consumptionSelections(key));
        if(target.checked)selected.add(target.value);else selected.delete(target.value);
        filters[key]=[...selected];
      }else return;
      apply();
    };
    form.closest('article').addEventListener('click',({target})=>{
      for(const menu of menus)if(!menu.contains(target))menu.open=false;
      const action=target.closest('[data-clear-choices],[data-select-choices]');
      if(!action)return;
      const menu=action.closest('[data-consumption-menu]');
      const filters=this.consumptionFilters(), key=menu.dataset.consumptionMenu, all=action.dataset.selectChoices;
      for(const field of key==='color'?['family','color','palette']:[key])delete filters[field];
      if(all)filters[all]=[...menu.querySelectorAll(`[data-choice="${all}"]`)].map(choice=>choice.value);
      menu.querySelector('summary').focus();
      apply();
    });
    form.onkeydown=event=>{
      if(event.key!=='Escape')return;
      const menu=event.target.closest('details[open]');
      if(menu){event.stopPropagation();menu.open=false;menu.querySelector('summary').focus();}
    };
    this.syncConsumptionMenus();
  }
  async openConsumptionGroups() {
    const catalog=await this.api('workspace/consumption-groups');
    if(this.view!=='consumption'||!this.isConnected)return;
    const e=escapeHtml;
    const titles=catalog.groups.map(group=>[group.id,`${group.name}${group.enabled?'':' (inaktiv)'}`]);
    const fields=`<label>Gruppe<select name="registered">${this.options([['','Neue Gruppe'],...titles],'')}</select></label><div data-group-fields></div>`;
    const newId=newRequestId();
    const overlay=this.editor('Gruppen verwalten',fields,async form=>{
      const kind=form.get('kind');
      const id=form.get('registered')||newId;
      const previous=catalog.groups.find(group=>group.id===id);
      const automatic=new Set(catalog.automatic_rolls?.[id]||[]);
      const checked=new Set(form.getAll('member'));
      const explicit=new Set(previous?.rolls||[]);
      const rolls=[...checked].filter(roll=>kind==='manual'||!automatic.has(roll)||explicit.has(roll));
      const excludedRolls=kind==='family'?[...new Set([...automatic,...explicit,...(previous?.excluded_rolls||[])])]
        .filter(roll=>!checked.has(roll)):[];
      const useDefault=kind==='family'&&form.has('use_default');
      const range=kind==='family'&&!useDefault&&form.has('color_range')?Object.fromEntries(
        ['hue_from','hue_to','light_from','light_to'].map(key=>[key,Number(form.get(key))])):null;
      await this.api('workspace/consumption-groups',{revision:catalog.revision,group:{id,kind,name:form.get('name'),
        color:form.get('swatch'),rolls,excluded_rolls:excludedRolls,range,enabled:form.has('enabled'),use_default:useDefault}});
      return {id,kind,enabled:form.has('enabled')};
    },{showSubmitText:true,onSaved:group=>this.applyConsumptionGroupChange(group)});
    const select=overlay.querySelector('[name=registered]'),body=overlay.querySelector('[data-group-fields]');
    const draw=()=>{
      const group=catalog.groups.find(item=>item.id===select.value)||{kind:'manual',name:'',color:'#8492a2',rolls:[],enabled:true};
      const range=group.range||{hue_from:0,hue_to:359,light_from:0,light_to:100};
      const defaultRule=(catalog.default_ids||[]).includes(group.id);
      const bound=(key,label,max)=>`<label>${label}<input type="number" name="${key}" min="0" max="${max}" step="1" value="${range[key]}" required></label>`;
      const labels={archived:' · archiviert',empty:' · leer',historical:' · historisch'};
      const automatic=new Set(catalog.automatic_rolls?.[group.id]||[]);
      const excluded=new Set(group.excluded_rolls||[]);
      const listed=new Set([...automatic,...excluded,...group.rolls]);
      const renderRoll=roll=>{
        const checked=!excluded.has(roll.id)&&(automatic.has(roll.id)||group.rolls.includes(roll.id));
        const state=excluded.has(roll.id)?' · ausgeschlossen':automatic.has(roll.id)?' · automatisch':'';
        return `<label><input type="checkbox" name="member" value="${e(roll.id)}"${checked?' checked':''}>${isRainbowColor(roll.color)?`<i class="swatch" aria-hidden="true" style="background:${roll.color}"></i>`:''}<span>${e(roll.name+(labels[roll.status]||'')+state+' · '+roll.id.slice(-8))}</span></label>`;
      };
      const assigned=catalog.rolls.filter(roll=>listed.has(roll.id)).map(renderRoll).join('');
      const other=catalog.rolls.filter(roll=>!listed.has(roll.id)).map(renderRoll).join('');
      body.innerHTML=`<label>Art<select name="kind">${this.options([['manual','Eigene Gruppe'],['family','Eigene Farbfamilie']],group.kind)}</select></label>
        <label>Name<input name="name" value="${e(group.name)}" maxlength="100" required></label>
        <label>Diagrammfarbe<input type="color" name="swatch" value="${e(group.color)}"></label>
        <label><input name="enabled" type="checkbox"${group.enabled?' checked':''}> Gruppe aktiv</label>
        <div class="qcc-group-range">${defaultRule?`<label><input name="use_default" type="checkbox"${group.use_default?' checked':''}> Standard-Farbregel verwenden</label>`:''}
        <label><input name="color_range" type="checkbox"${group.range?' checked':''}> Rollen im eigenen Farbbereich automatisch aufnehmen</label>
        <div><p class="note">Farbton in Grad. Über 359° weiter bei 0°, zum Beispiel 350° bis 15° für Rot. Helligkeit in Prozent grenzt helle und dunkle Töne ein.</p>
        <div class="qcc-range-fields">${bound('hue_from','Farbton von',359)}${bound('hue_to','Farbton bis',359)}${bound('light_from','Helligkeit von',100)}${bound('light_to','Helligkeit bis',100)}</div></div></div>
        <label>Rollen suchen<input type="search" data-group-search></label>
        ${assigned?`<div class="qcc-group-rolls" role="group" aria-label="Zugeordnete und ausgeschlossene Rollen">${assigned}</div>`:''}
        ${other?`<details data-group-other${!assigned?' open':''}><summary>Weitere Rollen</summary><div class="qcc-group-rolls" role="group" aria-label="Weitere Rollen auswählen">${other}</div></details>`:''}
        ${group.id?'<details><summary>Gruppe löschen</summary><p class="note">Die Rollen und ihre Verbrauchsbuchungen bleiben erhalten.</p><button type="button" data-delete-group>Gruppe endgültig löschen</button></details>':''}`;
      const toggleRange=()=>{
        const family=body.querySelector('[name=kind]').value==='family';
        const range=body.querySelector('.qcc-group-range');
        const standard=range.querySelector('[name=use_default]');
        const custom=range.querySelector('[name=color_range]');
        custom.disabled=!!standard?.checked;
        const active=family&&!custom.disabled&&custom.checked;
        range.hidden=!family;
        range.querySelector('div').hidden=!active;
        for(const input of range.querySelectorAll('input[type=number]'))input.disabled=!active;
      };
      body.querySelector('[name=kind]').onchange=toggleRange;
      body.querySelector('[name=color_range]').onchange=toggleRange;
      const standard=body.querySelector('[name=use_default]');
      if(standard)standard.onchange=toggleRange;
      const remove=body.querySelector('[data-delete-group]');
      if(remove)remove.onclick=async()=>{
        remove.disabled=true;
        try {
          await this.api('workspace/consumption-groups',{revision:catalog.revision,delete:group.id});
          overlay.querySelector('.cancel').click();
          this.applyConsumptionGroupChange({id:group.id,enabled:false});
        }catch(error){overlay.querySelector('.form-error').textContent=this.error(error);remove.disabled=false;}
      };
      body.querySelector('[data-group-search]').oninput=event=>{
        const query=event.target.value.trim().toLocaleLowerCase('de');
        const other=body.querySelector('[data-group-other]');
        if(query&&other)other.open=true;
        for(const roll of body.querySelectorAll('.qcc-group-rolls label'))roll.hidden=!roll.textContent.toLocaleLowerCase('de').includes(query);
      };
      toggleRange();
    };
    select.onchange=draw;draw();
  }
  applyConsumptionGroupChange(group) {
    const state=this.consumptionSettings();
    state.group=group.enabled?group.kind:'filament';
    state.groupKey=group.enabled?'group:'+group.id:null;
    if(!group.enabled||group.kind!=='family')this.consumptionFilters().family=this.consumptionSelections('family').filter(id=>id!==group.id);
    this.consumptionKey=null;
    this.rememberWorkspace();void this.loadConsumption();
  }
  consumptionWaiting() {
    return !this.consumptionError&&(this.consumptionLoading||!this.consumption||!this.consumptionCharts);
  }
  consumptionPanelContent() {
    if(this.consumptionError)return `<p class="notice warn" role="alert">${escapeHtml(this.consumptionError)}</p>`;
    if(this.consumptionWaiting())return CONSUMPTION_SKELETON;
    return this.consumptionCharts.renderConsumptionCharts(this.consumption,this.consumptionSettings(),this.consumptionFilters(),{
      orderLink:id=>this.viewLink('orders','Auftrag öffnen','clipboard-text-search-outline',{open_order:id}),
      printButton:id=>this.button('Druckkosten','cost-job',id)
    });
  }
  updateConsumption() {
    const panel=this.shadowRoot.querySelector('[data-consumption-panel]');
    if(!panel){if(this.view==='consumption'&&!this.editing)this.render();return;}
    if(this.editing)return;
    const previous=this.shadowRoot.activeElement;
    const scroller=panel.querySelector('.qcc-scroll'),offset=scroller?.scrollLeft||0;
    panel.setAttribute('aria-busy',String(this.consumptionWaiting()));
    panel.innerHTML=this.consumptionPanelContent();
    this.bindConsumptionPanel(panel);
    const nextScroller=panel.querySelector('.qcc-scroll');
    if(nextScroller)nextScroller.scrollLeft=offset;
    if(previous&&panel!==previous){
      const ids=['consumptionChart','consumptionGroup','consumptionOrder','qccUnit','qccTimeline','qccToggle'];
      const newFocus=[...panel.querySelectorAll('button,select,input')].find(input=>
        ids.some(id=>previous.dataset?.[id]!==undefined&&input.dataset[id]===previous.dataset[id]));
      newFocus?.focus({preventScroll:true});
    }
    this.syncConsumptionMenus();
  }
  bindConsumptionPanel(panel) {
    if(!panel||this.consumptionWaiting()||this.consumptionError)return;
    this.bindActions(panel);
    const state=this.consumptionSettings();
    this.consumptionCharts.paintConsumptionCharts(panel);
    const apply=()=>{this.rememberWorkspace();this.updateConsumption();};
    panel.onchange=event=>{
      const input=event.target;
      const key=input.dataset.consumptionChart;
      if(key){
        state[key]=input.value;
        if(key==='group'){state.groupKey=null;state.printList=false;state.tonesOpen=false;}
        apply();
      }else if(input.dataset.consumptionOrder!==undefined){
        const previous=state.orders??[...panel.querySelectorAll('[data-consumption-order]')]
          .filter(choice=>choice.checked&&choice!==input).map(choice=>choice.dataset.consumptionOrder);
        state.orders=input.checked?[...new Set([...previous,input.dataset.consumptionOrder])]:
          previous.filter(id=>id!==input.dataset.consumptionOrder);
        apply();
      }
    };
    panel.onclick=event=>{
      const button=event.target.closest('button');
      if(!button||button.dataset.action)return;
      const data=button.dataset;
      if(data.consumptionGroup!==undefined){
        state.groupKey=data.consumptionGroup;state.printList=false;state.tonesOpen=false;
      }else if(data.qccUnit)state.unit=data.qccUnit;
      else if(data.qccTimeline)state.timeline=data.qccTimeline;
      else if(data.qccToggle)state[data.qccToggle]=!state[data.qccToggle];
      else if(data.qccResetOrders!==undefined)state.orders=null;
      else return;
      apply();
    };
    for(const details of panel.querySelectorAll('details[data-qcc-disclosure]')){
      details.ontoggle=()=>{if(details.isConnected){state[details.dataset.qccDisclosure]=details.open;this.rememberWorkspace();}};
    }
  }
  statusIntentKey() { return 'quack-order-status-'+(this._hass?.user?.id||'local'); }
  orderStatusIntents() {
    try {return JSON.parse(localStorage.getItem(this.statusIntentKey())||'{}')||{};}
    catch (_) {return {};}
  }
  storeStatusIntent(uuid, intent) {
    const intents=this.orderStatusIntents();
    if(intent)intents[uuid]=intent;
    else delete intents[uuid];
    localStorage.setItem(this.statusIntentKey(),JSON.stringify(intents));
  }
  async applyOrderStatus(intent) {
    const stored=this.orderStatusIntents()[intent.uuid];
    if(!stored||stored.request_key!==intent.request_key||stored.problem)return;
    const {uuid,status,expected_status,request_key}=intent;
    const update=(next)=>{
      if(this.orderStatusIntents()[uuid]?.request_key===request_key)this.storeStatusIntent(uuid,next);
    };
    try {
      const current=await this.api('workspace/order-status?uuid='+encodeURIComponent(uuid));
      if(current.status===status){update(null);return true;}
      if(current.archived||current.status!==expected_status){
        update({...stored,problem:current.archived?'Auftrag wurde archiviert.':`Status inzwischen „${this.label(current.status)}“. Bitte erneut prüfen.`});
        return;
      }
      if(this.orderStatusIntents()[uuid]?.request_key!==request_key)return;
      await this.api('action/order_status',{uuid,status,expected_status,request_key});
      update(null);
      return true;
    } catch (error) {
      const attempts=(stored.attempts||0)+1;
      const http=this.httpStatus(error);
      update({...stored,attempts,problem:attempts>=3||[400,401,403,404].includes(http)
        ?'Status konnte nicht gespeichert werden. Bitte erneut prüfen.':''});
    }
  }
  async resumeOrderStatuses() {
    if(!this.data?.can_edit||this.resumingStatus||this.view!=='orders')return;
    const pending=Object.values(this.orderStatusIntents()).filter(intent=>!intent.problem);
    if(!pending.length)return;
    this.resumingStatus=true;
    let confirmed=false;
    try {
      for(const intent of pending)if(await this.applyOrderStatus(intent))confirmed=true;
    } finally {this.resumingStatus=false;}
    if(!this.editing){
      this.render();
      if(confirmed&&!this.loading)await this.refresh();
    }
  }
  editOrderStatus(id) {
    const order=this.data?.orders?.find(row=>row.id===id);
    if(!this.data?.can_edit||this.online===false||!order||order.archived)throw Error('Auftrag ist schreibgeschützt');
    const pending=this.orderStatusIntents()[id];
    const fields=`<p>${escapeHtml(order.title)}</p>${pending?.problem?`<p role="alert">${escapeHtml(pending.problem)}</p>`:''}<label>Status<select name="status">${this.options(ORDER_STATUSES.map(value=>[value,this.label(value)]),order.status)}</select></label>`;
    this.editor('Auftragsstatus ändern',fields,async form=>{
      const status=form.get('status');
      if(status===order.status){if(pending)this.storeStatusIntent(id,null);return;}
      const intent={uuid:id,status,expected_status:order.status,request_key:newRequestId(),attempts:0};
      try {this.storeStatusIntent(id,intent);}
      catch (_) {throw Error('Der Browser konnte die Statusänderung nicht für einen erneuten Versuch speichern.');}
      await this.applyOrderStatus(intent);
    },{onSaved:()=>void this.refresh()});
  }
  canCreateRoll() {
    return this.canChangeRoll('create') || (this.online !== false && this.data?.can_create_roll === true);
  }
  canChangeRoll(permission) {
    return this.online !== false && (this.data?.can_edit === true || this.data?.roll_permissions?.[permission] === true);
  }
  canManageAms() {
    return this.online !== false && this.data?.can_manage_ams === true;
  }
  async showAmsManagement() {
    if (!this.canManageAms()) return;
    const box=this.sheet('AMS verwalten',
      '<div data-ams-units></div><button type="button" data-ams-reload>AMS-Liste aktualisieren</button>');
    const list=box.querySelector('[data-ams-units]'), reload=box.querySelector('[data-ams-reload]');
    const close=box.querySelector('[data-close]'), status=box.querySelector('.sheet-error');
    const e=escapeHtml;
    let saving=false;

    const change=async (unit,revision)=>{
      if (saving || !this.canManageAms() || (!unit.active && !unit.available)) return;
      saving=true;
      close.disabled=true;
      reload.disabled=true;
      box.querySelectorAll('[data-ams-id]').forEach(button=>{button.disabled=true;});
      status.textContent='';
      let problem='';
      try {
        await this.api('ams',{id:unit.id,enabled:!unit.active,revision});
        this.message=`${unit.label} ${unit.active?'deaktiviert':'aktiviert'}.`;
      } catch (error) {
        const code=Number(error?.status ?? error?.status_code ?? error?.statusCode ?? error?.code);
        problem=code===409 ? `${this.error(error)} Bitte den aktuellen AMS-Status erneut prüfen.` : this.error(error);
      }
      try {
        await this.refresh();
        await load(problem);
      } finally {
        saving=false;
        close.disabled=false;
      }
    };

    const load=async (problem='')=>{
      reload.disabled=true;
      status.textContent=problem;
      list.innerHTML='<p role="status">AMS-Liste wird geladen …</p>';
      try {
        const {revision,units}=await this.api('ams');
        if (!box.isConnected) return;
        const rows=units.map(unit=>{
          const action=unit.active?'Deaktivieren':'Aktivieren';
          const disabled=!this.canManageAms() || (!unit.active && !unit.available);
          return `<li><b>${e(unit.label)}</b><p>${unit.active?'In HA aktiv':'In HA inaktiv'} · ${unit.available?'Am Drucker erkannt':'Nicht verfügbar'}<br>${unit.slots.map(e).join(' · ')}</p><button type="button" data-ams-id="${e(unit.id)}" aria-label="${e(unit.label+' '+action.toLowerCase())}" ${disabled?'disabled':''}>${action}</button></li>`;
        }).join('');
        list.innerHTML=rows?`<ul class="permission-list">${rows}</ul>`:
          '<p>Kein zusätzliches AMS erkannt. Verbinde das AMS mit dem Drucker und aktualisiere die Liste. Falls es weiterhin fehlt, lade die Bambu Lab-Integration in den Einstellungen neu.</p>';
        box.querySelectorAll('[data-ams-id]').forEach(button=>{
          const unit=units.find(item=>item.id===Number(button.dataset.amsId));
          button.onclick=()=>change(unit,revision);
        });
      } catch (error) {
        list.innerHTML='';
        status.textContent=[problem,`AMS-Liste konnte nicht geladen werden. ${this.error(error)}`].filter(Boolean).join(' ');
      } finally {
        reload.disabled=false;
      }
    };
    reload.onclick=()=>load();
    await load();
  }
  async showRollPermissions() {
    if (this.data?.can_manage_roll_permissions!==true||this.online===false) return;
    const settings=await this.api('roll_permissions'), e=escapeHtml;
    if (!settings.available) {this.sheet('Berechtigungen','<p>Freigaben sind derzeit nicht verfügbar.</p>');return;}
    const accounts=settings.accounts||[];
    const rows=accounts.map(row=>{
      const active=Object.entries(rollPermissionLabels).filter(([id])=>row.permissions?.[id]).map(([,label])=>label);
      return `<li><b>${e(row.name)}</b><p>${e(active.join(' · ') || 'Keine Schreibrechte')}</p><button type="button" data-permission-account="${e(row.user_id)}" aria-label="${e('Rechte bearbeiten für '+row.name)}">Rechte bearbeiten</button></li>`;
    }).join('');
    const body=accounts.length?`<ul class="permission-list">${rows}</ul>`:'<p>Hier erscheinen aktive Nicht-Admin-Konten mit bestehendem Materialzugriff.</p>';
    const box=this.sheet('Berechtigungen',body);
    box.querySelectorAll('[data-permission-account]').forEach(button=>button.onclick=()=>{
      const row=accounts.find(item=>item.user_id===button.dataset.permissionAccount);
      if(!row||this.data?.can_manage_roll_permissions!==true||this.online===false)return;
      const fields=Object.entries(rollPermissionLabels).map(([id,label])=>
        `<label><input type="checkbox" name="${id}" ${row.permissions?.[id]?'checked':''}> ${e(label)}</label>`).join('');
      this.editor(`Rechte für ${row.name}`,`<fieldset><legend>Filamentrollen</legend>${fields}</fieldset>`,async form=>{
        const permissions=Object.fromEntries(Object.keys(rollPermissionLabels).map(id=>[id,form.has(id)]));
        await this.api('roll_permissions',{user_id:row.user_id,permissions,expected:row.permissions});
        this.message=`Rechte für ${row.name} gespeichert`;
      },{submitLabel:'Rechte speichern',onSaved:()=>{void this.showRollPermissions().catch(error=>{this.message=this.error(error);this.render();});}});
    });
  }
  rainbowSummary(roll) {
    const preview=roll.rainbow_preview, gradient=rainbowGradient(preview?.colors);
    const swatch=gradient ? `<span role="img" aria-label="${escapeHtml(preview.colors.join(', '))}" style="display:block;width:min(100%,16rem);height:12px;border-radius:4px;background:${gradient}"></span>` : '';
    const readout=gradient ? `${escapeHtml(preview.spacing)} ${preview.grams?'g':'mm'} je Farbwechsel` : 'Kein Verlauf gespeichert';
    const writable=this.data?.can_edit===true && this.online!==false;
    const actions=writable ? `<div class="detail-actions">${this.rollButton('Verlauf bearbeiten','palette-outline','rainbow-edit',roll.uuid)}${gradient?this.rollButton('Verlauf entfernen','delete-outline','rainbow-remove',roll.uuid):''}</div>` : '';
    return `<section aria-label="Regenbogen-Vorschau"><h4>Regenbogen-Vorschau</h4>${swatch}<p>${readout}</p>${actions}</section>`;
  }
  showRainbowEditor(id, remove) {
    const roll=this.roll(id);
    if (!roll || this.data?.can_edit!==true || this.online===false) throw Error('Bestand ist schreibgeschützt');
    let revision=this.data.revision, attempt;
    const preview=roll.rainbow_preview;
    const body=`<p>${escapeHtml(rollDisplayName(roll))}</p><p data-rainbow-current></p>`;
    const fields=body+(remove?'<p>Den gespeicherten Verlauf von dieser Rolle entfernen?</p>':this.rainbowFields(preview));
    let readPreview;
    const overlay=this.editor(remove?'Verlauf entfernen':'Regenbogen-Vorschau',fields,async form=>{
      if (this.data?.can_edit!==true || this.online===false || this.busy) throw Error('Speichern derzeit nicht möglich');
      const desired=remove?null:readPreview(form);
      if (!attempt || JSON.stringify(attempt.rainbow_preview)!==JSON.stringify(desired)) {
        attempt={spool_uuid:id,revision,request_key:newRequestId(),rainbow_preview:desired};
      }
      try { await this.action('rainbow_preview',attempt); }
      catch(error) {
        if (Number(error?.status ?? error?.status_code ?? error?.statusCode ?? error?.code)!==409) throw error;
        await this.refresh();
        if (this.online===false || !this.roll(id)) throw error;
        revision=this.data.revision;
        attempt=undefined;
        const current=this.roll(id).rainbow_preview;
        overlay.querySelector('[data-rainbow-current]').textContent=current
          ? `Aktuell gespeichert: ${current.colors.join(' → ')} · ${current.spacing} ${current.grams?'g':'mm'}`
          : 'Aktuell ist kein Verlauf gespeichert.';
        throw Error('Die Rolle wurde zwischenzeitlich geändert. Prüfe den aktuellen Stand und speichere bei Bedarf erneut.');
      }
    },{submitLabel:remove?'Verlauf entfernen':'Speichern'});
    if (!remove) readPreview=this.mountRainbowFields(overlay,roll);
  }
  rainbowFields(preview, selectable=false) {
    const picker=selectable?`<label>Farbtyp<select name="color_type"><option value="solid">Einfarbig</option><option value="rainbow" ${preview?'selected':''}>Regenbogen (Farbverlauf)</option></select></label>`:'';
    const inactive=selectable&&!preview?' hidden disabled':'';
    return picker+`<fieldset data-rainbow-settings${inactive}><legend>Farbverlauf</legend>
      <div data-rainbow-colors></div><button type="button" data-rainbow-add>Farbe hinzufügen</button>
      ${this.field('spacing','Abstand je Farbwechsel',preview?.spacing ?? 150,'number',true)}
      <label>Einheit<select name="unit"><option value="mm">Millimeter</option><option value="g" ${preview?.grams?'selected':''}>Gramm</option></select></label>
      <span data-rainbow-gradient aria-hidden="true" style="display:block;height:16px;border-radius:4px;margin:12px 0"></span>
      <small>Die Startfarbe im Projekt ist eine Schätzung.</small></fieldset>`;
  }
  mountRainbowFields(overlay, roll) {
    const colors=roll.rainbow_preview?.colors.slice() || [isRainbowColor(roll.color)?roll.color:'#26A69A','#F06292'];
    const colorType=overlay.querySelector('[name=color_type]');
    if (colorType) {
      const settings=overlay.querySelector('[data-rainbow-settings]');
      colorType.onchange=()=>{settings.hidden=settings.disabled=colorType.value!=='rainbow';};
    }
    const rows=overlay.querySelector('[data-rainbow-colors]'), add=overlay.querySelector('[data-rainbow-add]');
    const gradient=overlay.querySelector('[data-rainbow-gradient]');
    const updatePreview=()=>{gradient.style.background=rainbowGradient(colors);};
    const renderColors=()=>{
      rows.innerHTML=colors.map((color,i)=>`<div data-rainbow-row><label>Farbe ${i+1}<input type="color" value="${color}"></label><button type="button" data-up aria-label="Farbe ${i+1} nach oben" ${i===0?'disabled':''}>↑</button><button type="button" data-down aria-label="Farbe ${i+1} nach unten" ${i===colors.length-1?'disabled':''}>↓</button><button type="button" data-remove aria-label="Farbe ${i+1} entfernen" ${colors.length<=2?'disabled':''}>×</button></div>`).join('');
      rows.querySelectorAll('[data-rainbow-row]').forEach((row,i)=>{
        const input=row.querySelector('input');
        input.oninput=()=>{colors[i]=input.value;updatePreview();};
        const move=(delta,direction)=>{
          [colors[i],colors[i+delta]]=[colors[i+delta],colors[i]];
          renderColors();
          const moved=rows.children[i+delta];
          const button=moved.querySelector(direction);
          (button.disabled?moved.querySelector('input'):button).focus();
        };
        row.querySelector('[data-up]').onclick=()=>move(-1,'[data-up]');
        row.querySelector('[data-down]').onclick=()=>move(1,'[data-down]');
        row.querySelector('[data-remove]').onclick=()=>{
          colors.splice(i,1);renderColors();rows.children[Math.min(i,colors.length-1)].querySelector('input').focus();
        };
      });
      add.disabled=colors.length>=7;
      updatePreview();
    };
    add.onclick=()=>{colors.push(colors.at(-1));renderColors();rows.lastElementChild.querySelector('input').focus();};
    renderColors();
    return form=>{
      if (colorType && colorType.value!=='rainbow') return null;
      const spacing=Number(form.get('spacing'));
      if (!Number.isFinite(spacing) || spacing<=0) throw Error('Der Abstand muss größer als null sein.');
      return {colors:colors.slice(),spacing,grams:form.get('unit')==='g'};
    };
  }
  async action(name, data) {
    if (this.busy) return; this.busy=true;
    try {
      let result;
      if(name==='reconcile_observed' && this.data?.rest_v1_routes===true) {
        const {job_uuid,...body}=data;
        result=await this.api('v1/print-jobs/'+encodeURIComponent(job_uuid)+'/settlements',{...body,confirmed:true});
      } else result=await this.api('action/'+name,data);
      this.message='Gespeichert'; await this.refresh(); return result;
    }
    catch(e) { this.message=this.error(e); throw e; }
    finally { this.busy=false; }
  }
  preheatPhase(phase) {
    return ({heating:'Wird vorgeheizt',selecting_air:'Umluft wird eingestellt',conditioning_bed:'Druckbett wird vorbereitet',
      ready:'Bereit zur erneuten Druckprüfung',interrupted:'Unterbrochen',cancelled:'Abgebrochen',expired:'Abgelaufen',
      failed:'Fehlgeschlagen',manual_takeover:'Manuell übernommen',handoff:'An Druck übergeben',needs_review:'Prüfung nötig'})[phase]||'Unbekannt';
  }
  preheatSummary(id) {
    const state=this.data?.job_preheats?.find(row=>row.job_uuid===id);
    return state?`<small>Vorheizung: ${escapeHtml(this.preheatPhase(state.phase))} ${this.button('Vorheizung öffnen','preheat',id)}</small>`:'';
  }
  async showPreheat(id) {
    const state=await this.api('preheat/'+encodeURIComponent(id)),e=escapeHtml;
    const telemetry=state.telemetry||{},parameters=state.parameters||{};
    const terminal=['cancelled','expired','failed','manual_takeover','handoff','needs_review'].includes(state.phase);
    const writable=this.data?.can_edit&&this.online!==false;
    const number=value=>Number.isFinite(value)?e(value)+' °C':'Unbekannt';
    const reason=({stale_status:'Frische Druckermeldung fehlt.',stale_bed_temp:'Frische Betttemperatur fehlt.',
      door_open_or_unknown:'Tür offen oder Zustand unbekannt.',idle_protection_unavailable:'Leerlaufschutz nicht bestätigt.',
      maintenance_mode:'Wartungsmodus aktiv oder unbekannt.',printer_busy_or_unknown:'Drucker beschäftigt oder Zustand unbekannt.',
      warming_bed:'Druckbett wird aufgeheizt.',stabilizing:'Temperaturverlauf wird geprüft.',stable:'Temperaturverlauf ist stabil.',
      user_cancelled:'Vorheizung wurde abgebrochen.',not_required:'Vorheizung ist für diesen Druck deaktiviert.',
      manual_override:'Kammerwartezeit wurde bewusst übersprungen.',deadline:'Zeitlimit erreicht.',
      heater_command_failed:'Heizbefehl konnte nicht bestätigt werden.'})[state.reason]||'Aktuellen Druckerzustand prüfen.';
    let body=`<p><b>${e(this.data.jobs?.find(job=>job.uuid===id)?.name||'Druck')}</b></p><p role="status">${e(this.preheatPhase(state.phase))}</p><p>${e(reason)}</p>`;
    body+=`<p>Kammer: ${number(telemetry.chamber_temp)} · Ziel: ${number(parameters.chamber_target)}<br>Druckbett: ${number(telemetry.bed_temp)} · Gemeldeter Sollwert: ${number(telemetry.bed_target)}<br>Druckbett beim Druck: ${number(parameters.print_bed_target)}</p>`;
    if(Number.isFinite(state.expires_at))body+=`<p>Zeitlimit: ${e(new Date(state.expires_at*1000).toLocaleString('de-DE'))}</p>`;
    body+='<p class="note">Die angezeigten Messwerte stammen aus der letzten Druckermeldung. Vor dem Start prüft QuackSlicer die Freigabe erneut. Diese Ansicht startet keinen Druck.</p>';
    body+=this.button('Erneut prüfen','preheat-refresh',id);
    if(writable&&!terminal){
      body+=this.button('Vorheizung abbrechen','preheat-cancel',id);
      if(state.phase==='interrupted')body+=this.button('Vorheizung erneut versuchen','preheat-retry',id);
      if(parameters.enabled&&state.reason!=='manual_override')body+=this.button('Kammerwartezeit überspringen','preheat-skip',id);
      body+=this.button('Einmal um 5 Minuten verlängern','preheat-extend',id);
    }
    const box=this.sheet('Vorheizung',body);
    box.querySelectorAll('[data-action]').forEach(button=>button.onclick=()=>this.handle(button.dataset.action,button.dataset.id));
  }
  async editPreheat(id,command) {
    if(!this.data?.can_edit||this.online===false)throw Error('Bestand ist schreibgeschützt');
    if(!['cancel','retry','skip','extend'].includes(command))throw Error('Ungültige Vorheizaktion');
    const state=await this.api('preheat/'+encodeURIComponent(id));
    const descriptions={cancel:['Vorheizung abbrechen','Vorheizung dieses Druckversuchs abbrechen. Weitere Heizauffrischungen enden; der aktivierte Leerlaufschutz des Druckers übernimmt die Abkühlung.'],
      retry:['Vorheizung erneut versuchen','Den unterbrochenen Vorheizversuch mit frischen Druckerdaten erneut prüfen.'],
      skip:['Kammerwartezeit überspringen','Kammerwartezeit bewusst überspringen. Das Druckbett wird vor der Druckfreigabe auf die vorgesehene Drucktemperatur zurückgeführt.'],
      extend:['Vorheizung verlängern','Das Zeitlimit einmal um 5 Minuten verlängern. Ein bereits abgelaufener Versuch wird dadurch nicht reaktiviert.']};
    const [title,description]=descriptions[command];
    const data={request_key:newRequestId(),instance_id:state.instance_id,version:state.version};
    if(command==='extend')data.seconds=300;
    this.editor(title,`<p>${escapeHtml(description)}</p>`,async()=>{
      const result=await this.api('preheat/'+encodeURIComponent(id)+'/'+command,data);
      this.message='Vorheizung aktualisiert';await this.refresh();return result;
    },{submitLabel:'Bestätigen',onSaved:()=>{void this.showPreheat(id).catch(error=>{this.message=this.error(error);this.render();});}});
  }
  roll(id) { return this.data.spools.find(s=>s.uuid===id); }
  grams(v) { return ((v||0)/1000).toLocaleString(undefined,{maximumFractionDigits:3}); }
  money(v, currency='EUR') { return v==null ? '—' : (v/1e6).toLocaleString(undefined,{style:'currency',currency}); }
  unitCost(v,currency='EUR') { return (v/1e6).toLocaleString(undefined,{style:'currency',currency,minimumFractionDigits:2,maximumFractionDigits:6}); }
  costAmount(row,field) { return row.summary?escapeHtml(this.money(row.summary[field],row.summary.currency)):`<span class="warn">${escapeHtml(row.error||'Kosten nicht verfügbar')}</span>`; }
  costTable(summary) {
    const labels={material_cost_micros:'Material',electricity_cost_micros:'Strom',machine_wear_cost_micros:'Maschinenverschleiß',maintenance_cost_micros:'Wartung',repair_reserve_cost_micros:'Reparaturrücklage',design_cost_micros:'Konstruktion',other_cost_micros:'Sonstige Kosten',total_cost_micros:'Interne Kosten',billable_subtotal_micros:'Berechenbare Zwischensumme',discount_micros:'Rabatt',calculated_invoice_micros:'Berechnet (netto)',quoted_price_micros:'Angebot',invoice_amount_micros:'Erfasster Rechnungsbetrag'};
    return this.table(['Kostenart','Betrag'],Object.entries(labels).map(([key,label])=>`<tr><td>${label}</td><td>${escapeHtml(this.money(summary[key],summary.currency))}</td></tr>`));
  }
  invoiceLines(lines, currency) {
    const e=escapeHtml;
    return this.table(['Beschreibung','Interne Kosten','Rechnung'],lines.map(line=>{
      const swatch=/^#[0-9a-f]{6}$/i.test(line.color_hex)?`<span class="swatch" style="background:${line.color_hex}"></span>`:'';
      return `<tr><td>${swatch}${e(this.invoiceLineCopy(line,currency).description)}<small>${e(this.invoiceLineCopy(line,currency).detail)}${line.included?'':' · Nicht berechnet'}</small></td><td>${e(this.money(line.internal_amount_micros,currency))}</td><td>${e(this.money(line.invoice_amount_micros,currency))}</td></tr>`;
    }));
  }
  invoiceDocument(invoice) {
    const e=escapeHtml,d=invoice.details,t=invoice.totals,m=value=>e(this.money(value,invoice.currency));
    return `<!doctype html><html lang="de"><head><meta charset="utf-8"><meta name="viewport" content="width=device-width,initial-scale=1"><title>Rechnung ${e(d.invoice_number)}</title><style>
      body{font:14px system-ui;color:#132f3e;background:white;max-width:960px;margin:32px auto;padding:24px}h1{border-bottom:4px solid #23798c;padding-bottom:12px}h2{font-size:18px}header,.parties{display:flex;justify-content:space-between;gap:32px}.parties>section{flex:1}.address{white-space:pre-wrap}table{width:100%;border-collapse:collapse;margin:24px 0}td,th{text-align:left;padding:10px;border-bottom:1px solid #cdd9dd;vertical-align:top}th{background:#eff4f6}td:not(:first-child),th:not(:first-child){text-align:right;white-space:nowrap}small{display:block;color:#526774;margin-top:5px}.swatch{display:inline-block;width:12px;height:12px;border:1px solid #777;border-radius:50%;margin-right:6px}.totals{margin-left:auto;max-width:440px}.totals p{display:flex;justify-content:space-between;gap:20px}.gross{border-top:2px solid #23798c;padding-top:14px;font-size:20px}footer{border-top:1px solid #cdd9dd;margin-top:30px;padding-top:14px;font-size:11px;overflow-wrap:anywhere}@media print{body{margin:0;padding:0;max-width:none}tr{break-inside:avoid}thead{display:table-header-group}.totals,.parties{break-inside:avoid}@page{size:A4;margin:16mm}}
      </style></head><body><header><h1>Rechnung</h1><p><b>${e(d.invoice_number)}</b><br>Rechnungsdatum: ${e(d.invoice_date)}<br>Leistungsdatum: ${e(d.service_date)}<br>Fällig am: ${e(d.due_date)}</p></header><div class="parties"><section><h2>Aussteller</h2><b>${e(d.seller_name)}</b><p class="address">${e(d.seller_address)}</p><p>${e(d.seller_contact)}<br>${e(d.tax_identifier)}</p></section><section><h2>Empfänger</h2><b>${e(d.customer_name)}</b><p class="address">${e(d.customer_address)}</p></section></div><p>Auftrag: ${e(invoice.order_title||invoice.order_uuid)}</p>${this.invoiceLines(invoice.lines,invoice.currency)}<div class="totals"><p>Interne Kosten <span>${m(t.internal_cost_micros)}</span></p><p>Nettobetrag <b>${m(t.net_micros)}</b></p><p>Umsatzsteuer ${d.small_business?'':e(d.vat_basis_points/100)+'%'} <span>${m(t.tax_micros)}</span></p><p class="gross">Gesamtbetrag <b>${m(t.gross_micros)}</b></p></div><p>${d.small_business?'Bei der gewählten Kleinunternehmerregelung wird keine Umsatzsteuer ausgewiesen.':''}</p><footer>Gespeicherte Rechnung ${e(invoice.id)} · ${e(invoice.created_at)}<br>Erstellt aus den erfassten Drucken und Kosteneinstellungen in Home Assistant. Spätere Auftragskorrekturen verändern dieses gespeicherte Dokument nicht.</footer></body></html>`;
  }
  invoiceText(invoice) {
    const d=invoice.details,t=invoice.totals,m=value=>this.money(value,invoice.currency);
    return [`Rechnung ${d.invoice_number}`,d.seller_name,d.seller_address,d.seller_contact,d.tax_identifier,'',`Empfänger: ${d.customer_name}`,d.customer_address,`Rechnungsdatum: ${d.invoice_date}`,`Leistungsdatum: ${d.service_date}`,`Fällig am: ${d.due_date}`,`Auftrag: ${invoice.order_title||invoice.order_uuid}`,'',...invoice.lines.map(line=>`${this.invoiceLineCopy(line,invoice.currency).description}\t${this.invoiceLineCopy(line,invoice.currency).detail}${line.included?'':' (Nicht berechnet)'}\t${m(line.internal_amount_micros)}\t${m(line.invoice_amount_micros)}`),'',`Interne Kosten: ${m(t.internal_cost_micros)}`,`Netto: ${m(t.net_micros)}`,`Umsatzsteuer: ${m(t.tax_micros)}`,`Gesamtbetrag: ${m(t.gross_micros)}`,d.small_business?'Keine Umsatzsteuer (gewählte Kleinunternehmerregelung).':'',`Gespeicherte Rechnung: ${invoice.id} · ${invoice.created_at}`].join('\n');
  }
  downloadFile(name, content, mime) {
    // All exports are generated locally from the selected accounting view.
    const url=URL.createObjectURL(new Blob([content],{type:mime}));
    const link=document.createElement('a');link.href=url;link.download=name;link.click();
    setTimeout(()=>URL.revokeObjectURL(url),30000);
  }
  costStatementTable(result) {
    const e=escapeHtml,currency=result.summary.currency;
    return this.table(['Position','Betrag'],(result.invoice_lines||[]).map(line=>{
      const copy=this.invoiceLineCopy(line,currency);
      return `<tr><td>${e(copy.description)}<small>${e(copy.detail)}${line.included?'':' · Nicht berechnet'}</small></td><td>${e(this.money(line.invoice_amount_micros,currency))}</td></tr>`;
    }))+`<p class="cost-total"><b>Endsumme: ${e(this.money(result.summary.calculated_invoice_micros,currency))}</b></p>`;
  }
  costStatementDocument(result) {
    const e=escapeHtml;
    return `<!doctype html><html lang="de"><meta charset="utf-8"><title>Kostenaufstellung</title><style>body{font:16px system-ui;max-width:800px;margin:32px auto;padding:16px;color:#162f38}table{width:100%;border-collapse:collapse}td,th{text-align:left;padding:10px;border-bottom:1px solid #ddd}td:last-child{text-align:right}small{display:block;color:#666}.cost-total{text-align:right;font-size:22px}@media print{body{margin:0}tr{break-inside:avoid}}</style><h1>Kostenaufstellung</h1><p><b>${e(result.order.title)}</b> · ${e(result.customer?.name||'')}</p>${this.costStatementTable(result)}${result.payment?`<p>Bezahlt: ${e(this.money(result.payment.amount_micros,result.payment.currency))} · ${e(result.payment.paid_at)}</p>`:''}<p>Berechnet nach den aktuellen Mengen, Kostensätzen, Berechnungsschaltern und dem Auftragsrabatt. Geschätzter Verbrauch bleibt geschätzt.</p></html>`;
  }
  showCostStatement(result) {
    const box=this.sheet('Kostenaufstellung',`<p>${escapeHtml(result.order.title)}</p>${this.button('Drucken / Als PDF speichern','print-document')}${this.button('HTML herunterladen','download-html')}<p class="form-error" role="alert"></p><iframe title="Kostenaufstellung" sandbox="allow-same-origin allow-modals" style="width:100%;height:60vh;background:white"></iframe>`);
    const frame=box.querySelector('iframe');frame.srcdoc=this.costStatementDocument(result);
    box.querySelector('[data-action=print-document]').onclick=()=>{try{frame.contentWindow.focus();frame.contentWindow.print();}catch(error){box.querySelector('.form-error').textContent='Drucken ist hier nicht verfügbar. HTML herunterladen und im Browser drucken.';}};
    box.querySelector('[data-action=download-html]').onclick=()=>this.downloadFile('Kostenaufstellung.html',this.costStatementDocument(result),'text/html;charset=utf-8');
  }
  sheet(title,body) {
    this.colorPicker?.close();
    this.editing=true;
    const previous=this.shadowRoot.querySelector('.editor');if(previous)previous.remove();
    const box=document.createElement('div');box.className='editor';
    box.setAttribute('role','dialog');box.setAttribute('aria-modal','true');box.setAttribute('aria-label',title);
    box.innerHTML=`<div class="sheet wide"><header class="sheet-header"><h2>${escapeHtml(title)}</h2><button data-close class="roll-action" title="Schließen" aria-label="Schließen"><ha-icon icon="mdi:close" aria-hidden="true"></ha-icon></button></header><div class="sheet-body">${body}<p class="sheet-error" role="alert"></p></div></div>`;
    box.querySelector('[data-close]').onclick=()=>{this.editing=false;box.remove();this.render();void this.refresh();};
    this.shadowRoot.append(box);box.querySelector('[data-close]').focus({preventScroll:true});return box;
  }
  showSavedInvoice(invoice) {
    const name='invoice-'+String(invoice.details.invoice_number).replace(/[^a-z0-9_-]/gi,'_');
    const box=this.sheet('Gespeicherte Rechnung '+invoice.details.invoice_number,`<p>Dies ist die gespeicherte Rechnung in HA. Drucken öffnet den Druck- bzw. PDF-Dialog des Browsers.</p><div>${this.button('Drucken / Als PDF speichern','print-document')}${this.button('HTML herunterladen','download-html')}${this.button('Text herunterladen','download-text')}</div><p class="form-error" role="alert"></p><iframe title="Rechnungsvorschau" sandbox="allow-same-origin allow-modals" style="width:100%;height:60vh;background:white;border:1px solid #718296"></iframe>`);
    const frame=box.querySelector('iframe');frame.srcdoc=this.invoiceDocument(invoice);
    box.querySelector('[data-action=print-document]').onclick=()=>{try{frame.contentWindow.focus();frame.contentWindow.print();}catch(error){box.querySelector('.form-error').textContent='Drucken ist hier nicht verfügbar. HTML herunterladen und im Browser drucken.';}};
    box.querySelector('[data-action=download-html]').onclick=()=>this.downloadFile(name+'.html',this.invoiceDocument(invoice),'text/html;charset=utf-8');
    box.querySelector('[data-action=download-text]').onclick=()=>this.downloadFile(name+'.txt',this.invoiceText(invoice),'text/plain;charset=utf-8');
  }
  async showAccounting(scope,id) {
    const result=await this.api('accounting?'+scope+'_uuid='+encodeURIComponent(id)),e=escapeHtml;
    const locked=!this.data?.can_edit||this.online===false;
    let body='';
    if(scope==='order'){
      const o=result.order||this.data.orders.find(o=>o.id===id),customer=result.customer||this.data.customers.find(c=>c.id===o?.customer_id);
      body+=`<p><b>${e(o?.title||id)}</b> · ${e(customer?.name||'—')} · ${this.orderStatus(o)}</p>${this.orderIntakeDetails(o,result.intake)}<div class="detail-actions">${this.button('Links, Notizen und Skizze bearbeiten','edit-order-intake',id,locked||o?.archived)}${this.button('Auftrag bearbeiten','edit-order',id,locked||o?.archived)}${this.button('Auftragsstatus ändern','edit-order-status',id,locked||o?.archived)}${this.button(o?.archived?'Auftrag wiederherstellen':'Auftrag archivieren','archive-order',id,locked)}${this.viewLink('prints','Drucke dieses Auftrags','printer-3d',{order:id})}${customer?this.button('Kundendetails','customer-details',customer.id):''}</div>`;
    }
    if(scope==='order') {
      this.costStatementView=result;
      this.paymentRequestKey=newRequestId();
      body+=`<h3>Kostenaufstellung</h3>${this.costStatementTable(result)}${this.button('Kostenaufstellung drucken / speichern','cost-statement',id)}${this.button('Als bezahlt markieren und Auftrag archivieren','mark-paid',id,locked||!!result.order?.archived||!!result.payment)}`;
      if(result.payment)body+=`<p class="order-status order-status-completed"><ha-icon icon="mdi:cash-check" aria-hidden="true"></ha-icon>Bezahlt: ${e(this.money(result.payment.amount_micros,result.payment.currency))} · ${e(result.payment.paid_at)}</p>`;
    } else body+=this.costTable(result.summary);
    body+='<p class="note">Kosten verwenden die erfassten Mengen und Laufzeiten. Eine bewusste Rollenpreiskorrektur aktualisiert aktuelle Kosten in beiden Anwendungen; gespeicherte Rechnungen behalten ihre Werte. Geschätzter Verbrauch bleibt geschätzt. Offene Drucke können vorläufige Kosten enthalten. Erfasste Rechnungsbeträge und berechnete Nettobeträge werden getrennt angezeigt.</p>';
    if(scope==='order') {
      const costs=result.extra_costs||{items:[],legacy_cost_micros:result.order?.other_cost_micros||0};
      body+=`<h3>Sonderkostenpositionen</h3><p>Bezeichnung, Anzahl und Einzelwert erfassen. Die Summe zählt zu „Sonstige Kosten“; die Berechnung auf der Rechnung folgt den Auftragseinstellungen.</p>${this.button('Sonderkostenposition hinzufügen','new-extra-cost',id,locked||!!result.order?.archived)}`;
      if(costs.legacy_cost_micros)body+=`<p>Bisherige Pauschale: ${e(this.money(costs.legacy_cost_micros,result.summary.currency))}</p>`;
      body+=this.table(['Bezeichnung','Anzahl','Einzelwert','Gesamt','Aktionen'],costs.items.map(item=>`<tr><td>${e(item.description)}</td><td>${e((item.quantity_milli/1000).toLocaleString('de-DE',{maximumFractionDigits:3}))}</td><td>${e(this.unitCost(item.unit_price_micros,result.summary.currency))}</td><td>${e(this.money(item.total_micros,result.summary.currency))}</td><td>${this.button('Sonderkostenposition bearbeiten','edit-extra-cost',id+':'+item.id,locked||!!result.order?.archived)}${this.button('Sonderkostenposition entfernen','remove-extra-cost',id+':'+item.id,locked||!!result.order?.archived)}</td></tr>`));
      body+=`<h3>Zugeordnete Drucke</h3>`+this.table(['Druck','Status / Verbrauchsqualität','Interne Kosten'],(result.jobs||[]).map(row=>`<tr><td>${e(row.job?.job_name||row.name||row.uuid)}<small>${e(row.uuid)}</small></td><td>${e(this.label(row.job?.state||row.state))}<small>${e(this.label(row.consumption_quality))}</small></td><td>${this.costAmount(row,'total_cost_micros')}</td></tr>`));
      if(result.invoices?.length)body+=`<details><summary>Bisherige gespeicherte Rechnungen</summary>`+this.table(['Rechnung','Erstellt','Aktionen'],result.invoices.map(item=>`<tr><td>${e(item.details?.invoice_number||item.invoice_number)}</td><td>${e(item.created_at)}</td><td>${this.button('Öffnen','open-invoice',item.id)}</td></tr>`))+'</details>';
    }
    const record=result.order||result.job||result.customer||result;
    const box=this.sheet('Kosten · '+(record.title||record.job_name||record.name||id),body);
    box.querySelectorAll('[data-action]').forEach(button=>button.onclick=()=>this.handle(button.dataset.action,button.dataset.id));
  }
  orderIntakeDetails(order, intake={}) {
    const e=escapeHtml;
    const rows=(intake.components||[]).map(component=>{
      const link=orderComponentUrl(component.url);
      const heading=component.title?`<strong>${e(component.title)}</strong>`:'';
      const reference=link?`<a href="${e(link)}" target="_blank" rel="noopener noreferrer">${e(link)}</a>`:'';
      return `<li>${heading}${reference}${component.notes?`<p class="order-intake-notes">${e(component.notes)}</p>`:''}${component.sketch?.length?this.orderSketch(component.sketch,false):''}</li>`;
    });
    const sketch=intake.sketch||[];
    const due=intake.due_date?`<p>Fällig am <time datetime="${e(intake.due_date)}">${this.orderDateLabel(intake.due_date)}</time></p>`:'';
    const reminder=intake.reminder?`<p>${e(this.orderReminderLabel(intake.reminder))}</p>`:'';
    return `<small>Auftrags-ID <code>${e(order?.id)}</code></small>${due}${reminder}${order?.notes?`<p class="order-intake-notes">${e(order.notes)}</p>`:''}${rows.length?`<h3>Komponenten</h3><ul class="order-intake-components">${rows.join('')}</ul>`:''}${sketch.length?`<h3>Skizze</h3>${this.orderSketch(sketch,false)}`:''}`;
  }
  orderDateLabel(value) {
    return new Date(`${value}T12:00:00`).toLocaleDateString('de-DE',{day:'2-digit',month:'2-digit',year:'numeric'});
  }
  orderReminderLabel(entry) {
    const days=['Mo','Di','Mi','Do','Fr','Sa','So'];
    const dayText=entry.weekdays.map(day=>days[day]).join(', ');
    if(entry.repeat==='once')return `Erinnerung am ${this.orderDateLabel(entry.start_date)} um ${entry.time} Uhr`;
    const cadence=entry.repeat==='daily'?(entry.interval===1?'täglich':`alle ${entry.interval} Tage`):
      (entry.interval===1?dayText:`${dayText}, alle ${entry.interval} Wochen`);
    const start=entry.start_date?` ab ${this.orderDateLabel(entry.start_date)}`:'';
    return `Erinnerung ${cadence} um ${entry.time} Uhr${start}`;
  }
  orderReminderFields(entry={}) {
    const e=escapeHtml;
    const repeat=entry.repeat||'once';
    return `<div class="order-reminder-grid"><label>Wiederholung<select data-reminder-repeat>${this.options([['once','Einmalig'],['daily','Täglich'],['weekly','Wöchentlich']],repeat)}</select></label><label>Uhrzeit<input type="time" data-reminder-time value="${e(entry.time||'18:00')}"></label><label data-reminder-start-label>Startdatum<input type="date" data-reminder-start value="${e(entry.start_date)}"></label><label data-reminder-interval-label>Intervall<input type="number" data-reminder-interval min="1" max="365" step="1" value="${e(entry.interval||1)}"></label><label data-reminder-end-label>Enddatum (optional)<input type="date" data-reminder-end value="${e(entry.end_date)}"></label></div><fieldset class="order-reminder-weekdays"><legend>Wochentage</legend>${['Mo','Di','Mi','Do','Fr','Sa','So'].map((day,index)=>`<label><input type="checkbox" data-reminder-day="${index}" ${(entry.weekdays||[]).includes(index)?'checked':''}> ${day}</label>`).join('')}</fieldset>`;
  }
  bindOrderReminderFields(box) {
    const find=key=>box.querySelector(`[data-reminder-${key}]`);
    const repeat=find('repeat'), interval=find('interval');
    const weekdays=box.querySelector('.order-reminder-weekdays');
    const sync=()=>{
      const recurring=repeat.value!=='once';
      find('interval-label').hidden=!recurring;
      interval.disabled=!recurring;
      find('end-label').hidden=!recurring;
      weekdays.hidden=repeat.value!=='weekly';
      find('interval-label').firstChild.textContent=repeat.value==='weekly'?'Alle wie viele Wochen?':'Alle wie viele Tage?';
      const startRequired=!recurring||Number(interval.value)>1;
      find('start-label').firstChild.textContent=startRequired?'Startdatum':'Startdatum (optional)';
    };
    repeat.onchange=sync;
    interval.oninput=sync;
    sync();
    return ()=>{
      const start_date=find('start').value||null;
      const time=find('time').value;
      const recurring=repeat.value!=='once';
      const end_date=recurring?find('end').value||null:null;
      const step=recurring?Number(interval.value):1;
      if(!time)throw Error('Uhrzeit für die Erinnerung auswählen.');
      if(!Number.isInteger(step)||step<1||step>365)throw Error('Ein Intervall von 1 bis 365 eingeben.');
      if(!start_date&&(!recurring||step>1))throw Error('Startdatum für diese Wiederholung auswählen.');
      if(start_date&&end_date&&end_date<start_date)throw Error('Das Enddatum muss am oder nach dem Startdatum liegen.');
      const days=Array.from(weekdays.querySelectorAll('input:checked'),input=>Number(input.dataset.reminderDay));
      if(repeat.value==='weekly'&&!days.length)throw Error('Mindestens einen Wochentag auswählen.');
      return {time, start_date, end_date, repeat:repeat.value, interval:step, weekdays:repeat.value==='weekly'?days:[]};
    };
  }
  globalOrderReminderEditor() {
    if(!this.data.can_edit||this.online===false)throw Error('Bestand ist schreibgeschützt');
    const schedule=this.data.order_reminder_schedule;
    if(!schedule)throw Error('Erinnerungsplan neu laden.');
    const fields='<p>Jede Regel kann eine eigene Uhrzeit haben. Ohne Regeln ist die gemeinsame Erinnerung aus.</p><div data-reminder-rows></div><button type="button" data-add-reminder>+ Zeitregel</button>';
    const readers=new Map();
    const overlay=this.editor('Erinnerungsplan für offene Aufträge',fields,async()=>{
      const entries=Array.from(readers.values(),read=>read());
      this.data.order_reminder_schedule=await this.api('action/order_reminder_schedule',{revision:schedule.revision,entries});
      this.message='Erinnerungsplan gespeichert';
    },{showSubmitText:true});
    const rows=overlay.querySelector('[data-reminder-rows]');
    const add=overlay.querySelector('[data-add-reminder]');
    const update=()=>{add.disabled=readers.size>=35;};
    const addRow=(entry={},focus=false)=>{
      const row=document.createElement('fieldset');
      row.className='order-reminder-row';
      row.innerHTML=`<legend>Zeitregel</legend>${this.orderReminderFields(entry)}<button type="button" data-remove-reminder>Regel entfernen</button>`;
      row.querySelector('[data-remove-reminder]').onclick=()=>{readers.delete(row);row.remove();update();add.focus();};
      rows.append(row);
      readers.set(row,this.bindOrderReminderFields(row));
      update();
      if(focus)row.querySelector('select').focus();
    };
    schedule.entries.forEach(entry=>addRow(entry));
    add.onclick=()=>addRow({repeat:'weekly',weekdays:[0,1,2,3,4]},true);
  }
  orderSketch(strokes, editable) {
    const paths=strokes.map(stroke=>`<path d="${orderSketchPath(stroke)}"></path>`).join('');
    return `<svg class="order-sketch${editable?' order-sketch-input':''}" viewBox="0 0 1000 500" aria-label="${editable?'Skizze mit Finger oder Maus zeichnen':'Skizze des Auftrags'}" role="img"><g fill="none" stroke="currentColor" stroke-width="5" stroke-linecap="round" stroke-linejoin="round">${paths}</g></svg>`;
  }
  orderSketchEditor(strokes) {
    return `<div data-order-sketch>${this.orderSketch(strokes,true)}<div class="order-intake-controls"><button type="button" data-sketch-undo>Rückgängig</button><button type="button" data-sketch-clear>Skizze löschen</button></div></div>`;
  }
  bindOrderSketch(overlay, sketch) {
    const surface=overlay.querySelector('.order-sketch-input');
    const paths=surface.querySelector('g');
    const undo=overlay.querySelector('[data-sketch-undo]');
    const clear=overlay.querySelector('[data-sketch-clear]');
    let active=null;
    let path=null;
    let points=sketch.reduce((count,stroke)=>count+stroke.length,0);
    const point=event=>{
      const bounds=surface.getBoundingClientRect();
      const scale=Math.min(bounds.width/1000,bounds.height/500);
      const x=(event.clientX-bounds.left-(bounds.width-1000*scale)/2)/scale;
      const y=(event.clientY-bounds.top-(bounds.height-500*scale)/2)/scale;
      return [Math.round(Math.max(0,Math.min(1000,x))),Math.round(Math.max(0,Math.min(500,y)))];
    };
    const updateButtons=()=>{undo.disabled=clear.disabled=sketch.length===0;};
    surface.onpointerdown=event=>{
      if(active!==null||event.button!==0||sketch.length>=100||points>=8000)return;
      event.preventDefault();
      active=event.pointerId;
      surface.setPointerCapture(active);
      path=document.createElementNS('http://www.w3.org/2000/svg','path');
      const stroke=[point(event)];
      sketch.push(stroke);
      points++;
      path.setAttribute('d',orderSketchPath(stroke));
      paths.append(path);
      updateButtons();
    };
    surface.onpointermove=event=>{
      if(event.pointerId!==active||points>=8000)return;
      const stroke=sketch.at(-1), next=point(event), last=stroke.at(-1);
      if(Math.hypot(next[0]-last[0],next[1]-last[1])<2)return;
      stroke.push(next);
      points++;
      path.setAttribute('d',orderSketchPath(stroke));
    };
    const stop=event=>{if(event.pointerId===active){active=null;path=null;}};
    surface.onpointerup=surface.onpointercancel=surface.onlostpointercapture=stop;
    undo.onclick=()=>{
      if(active!==null||!sketch.length)return;
      points-=sketch.pop().length;
      paths.lastElementChild.remove();
      updateButtons();
    };
    clear.onclick=()=>{
      if(active!==null)return;
      sketch.length=0;
      points=0;
      paths.replaceChildren();
      updateButtons();
    };
    updateButtons();
  }
  quickOrderEditor(customerId='', record=null, intake={}) {
    if(!this.data.can_edit||this.online===false)throw Error('Bestand ist schreibgeschützt');
    const e=escapeHtml;
    const customers=this.data.customers.filter(customer=>!customer.archived).map(customer=>[customer.id,customer.name]);
    const selected=customerId||(!customers.length?'__new__':'');
    const customerField=record?'':`<label>Kunde<select name="customer_id" required>${this.options([['','Kunde auswählen'],...customers,['__new__','+ Neuen Kunden anlegen']],selected)}</select></label><div data-inline-customer hidden><label>Kundenname<input name="new_customer_name" maxlength="256" autocomplete="name"></label></div>`;
    const sketch=(intake.sketch||[]).map(stroke=>stroke.map(point=>[...point]));
    const fields=`${customerField}<div data-order-components></div><button type="button" data-add-component>+ Komponente</button><label>Auftragsnotiz <span class="muted">(optional)</span><textarea rows="2" name="notes" maxlength="4000">${e(record?.notes)}</textarea></label><details ${intake.due_date||intake.reminder?'open':''}><summary>Fälligkeit und Erinnerung</summary><label>Fällig am (optional)<input type="date" name="due_date" value="${e(intake.due_date)}"></label><label><input type="checkbox" data-order-reminder-toggle ${intake.reminder?'checked':''}> Eigene Erinnerung für diesen Auftrag</label><fieldset class="order-personal-reminder" data-personal-reminder>${this.orderReminderFields(intake.reminder||{start_date:intake.due_date})}</fieldset></details><details class="order-intake-sketch" ${sketch.length?'open':''}><summary>Auftragsskizze</summary>${this.orderSketchEditor(sketch)}</details>`;
    const drawings=new Map();
    let pending=null;
    const overlay=this.editor(record?'Links, Notizen und Skizze':'Neuer Auftrag',fields,async form=>{
      const components=Array.from(overlay.querySelectorAll('[data-component]'),row=>{
        const url=row.querySelector('[data-url]').value.trim();
        const link=orderComponentUrl(url,true);
        if(url&&!link){row.querySelector('[data-url]').focus();throw Error('Gültigen Link mit http:// oder https:// eingeben.');}
        return {id:row.dataset.component,url:link,title:row.querySelector('[data-title]').value,notes:row.querySelector('[data-notes]').value,sketch:drawings.get(row)};
      });
      const customer=form.get('customer_id');
      const points=[sketch,...drawings.values()].reduce((total,strokes)=>total+strokes.reduce((count,stroke)=>count+stroke.length,0),0);
      if(points>16000)throw Error('Die Skizzen enthalten zusammen zu viele Linienpunkte. Vereinfache eine Skizze.');
      const payload={notes:form.get('notes'),components,sketch,due_date:form.get('due_date')||null,
        reminder:reminderToggle.checked?readReminder():null};
      if(record){payload.uuid=record.id;payload.expected_updated_at=record.updated_at??null;}
      else if(customer==='__new__')payload.new_customer_name=String(form.get('new_customer_name')).trim();
      else payload.customer_id=customer;
      if(!record&&!payload.customer_id&&!payload.new_customer_name)throw Error('Kunde auswählen oder Namen eingeben.');
      const serialized=JSON.stringify(payload);
      if(pending&&pending.serialized!==serialized)throw Error('Speicherantwort unklar. Bitte versuche es mit denselben Eingaben erneut.');
      pending ||= {serialized,request:{...JSON.parse(serialized),request_key:newRequestId()}};
      try {
        const result=await this.api('action/quick_order',pending.request);
        this.message='Auftrag gespeichert';
        await this.refresh();
        return result;
      } catch(error) {
        const status=error.status||error.status_code||error.statusCode||error.body?.status_code;
        if(status>=400&&status<500)pending=null;
        throw error;
      }
    },{showSubmitText:true,onSaved:record?()=>this.handle('cost-order',record.id):undefined});
    const reminderToggle=overlay.querySelector('[data-order-reminder-toggle]');
    const personalFields=overlay.querySelector('[data-personal-reminder]');
    const readReminder=this.bindOrderReminderFields(personalFields);
    const syncReminder=()=>{
      personalFields.hidden=!reminderToggle.checked;
      personalFields.disabled=!reminderToggle.checked;
      const start=personalFields.querySelector('[data-reminder-start]');
      if(reminderToggle.checked&&!start.value)start.value=overlay.querySelector('[name=due_date]').value;
    };
    reminderToggle.onchange=syncReminder;
    syncReminder();
    const select=overlay.querySelector('[name=customer_id]');
    const name=overlay.querySelector('[name=new_customer_name]');
    if(select){
      const syncCustomer=()=>{
        const newCustomer=select.value==='__new__';
        name.closest('[data-inline-customer]').hidden=!newCustomer;
        name.required=newCustomer;
        name.disabled=!newCustomer;
      };
      select.onchange=()=>{syncCustomer();if(!name.disabled)name.focus();};
      syncCustomer();
    }
    const rows=overlay.querySelector('[data-order-components]');
    const add=overlay.querySelector('[data-add-component]');
    const addRow=(component={},focus=false)=>{
      const row=document.createElement('div');
      row.className='order-component';
      row.dataset.component=component.id||newRequestId();
      const drawing=(component.sketch||[]).map(stroke=>stroke.map(point=>[...point]));
      row.innerHTML=`<label>Titel (optional)<input data-title maxlength="256" value="${e(component.title)}"></label><div class="order-component-head"><label>Link <input data-url type="text" inputmode="url" autocapitalize="off" spellcheck="false" maxlength="4096" placeholder="https://…" value="${e(component.url)}"></label><button type="button" class="roll-action" data-remove-component aria-label="Komponente entfernen" title="Komponente entfernen"><ha-icon icon="mdi:close" aria-hidden="true"></ha-icon><span class="icon-fallback" aria-hidden="true">×</span></button></div><details ${drawing.length||component.notes?'open':''}><summary>Notiz und Skizze</summary><label>Notiz (optional)<textarea data-notes rows="2" maxlength="4000">${e(component.notes)}</textarea></label>${this.orderSketchEditor(drawing)}</details>`;
      row.querySelector('[data-remove-component]').onclick=()=>{drawings.delete(row);row.remove();add.disabled=false;add.focus();};
      rows.append(row);
      drawings.set(row,drawing);
      this.bindOrderSketch(row.querySelector('[data-order-sketch]'),drawing);
      add.disabled=rows.children.length>=50;
      if(focus)row.querySelector('[data-url]').focus();
    };
    const components=intake.components||[];
    if(components.length)components.forEach(component=>addRow(component));
    else addRow();
    add.onclick=()=>addRow({},true);
    this.bindOrderSketch(overlay.querySelector('.order-intake-sketch [data-order-sketch]'),sketch);
    (select&&(!select.value?select:select.value==='__new__'?name:rows.querySelector('[data-url]'))||rows.querySelector('[data-url]')).focus();
  }
  nfcText(en, de) { return de; }
  consumeNfc(scan) {
    if (window.QuackSlots?.isOpen()) return false;
    if (!this.data || this.editing || this.busy) return false;
    // Open the shared assignment dialog in the current native HA route.
    try { this.assignRoll(decodeSpool(scan.spool_uuid), '', scan); }
    catch(error) { this.message=this.error(error); this.render(); }
    return true; // Display (including rejection) consumes the scan; Save remains explicit.
  }
  chooseNfcRecipient(scan) {
    const fields=`<p>Für diese Zuweisung ein Gerät auswählen oder ohne Geräteauswahl fortfahren.</p><label>Gerät<select name="device_id"><option value="">Undefiniert – ohne festes Gerät</option>${this.options((scan.devices||[]).map(d=>[d.id,d.name]),'')}</select></label><label><input type="checkbox" name="remember"> Als Standard für mein Konto verwenden</label><p class="note">Ein bislang nicht verknüpftes Gerät wird dieser geöffneten Oberfläche zugeordnet. Wähle dafür das Gerät, auf dem du diesen Dialog geöffnet hast.</p><p class="note">Ohne Auswahl kann der Dialog auf mehreren Geräten deines Kontos erscheinen.</p>`;
    const choose=async(device,remember)=>{
      await window.QuackNfc.request('route_select',{request_id:scan.id,device_id:device||null,remember});
      window.QuackNfc.controller?.reset();
    };
    const overlay=this.editor('Gerät für die Zuweisung',fields,form=>choose(form.get('device_id'),form.has('remember')),{submitLabel:'Auswahl übernehmen'});
    overlay.querySelector('.cancel').onclick=async()=>{
      try {await choose(null,false);}
      catch(error){this.message=this.error(error);}
      finally{this.editing=false;overlay.remove();this.render();}
    };
  }
  labelBadges(id) {
    const status=this.labelStatus?.[id]||{};
    return ['nfc'].map(kind=>{
      const marked=status[kind]?.confirmed===true;
      const title=marked?(kind==='nfc'?'NFC-Tag beschrieben':'QR-Code gedruckt'):(kind==='nfc'?'NFC-Schreiben noch nicht bestätigt':'QR-Druck noch nicht bestätigt');
      return `<span class="label-status ${marked?'confirmed':'muted'}" title="${title}" aria-label="${title}"><ha-icon icon="mdi:${kind==='nfc'?'nfc':'qrcode'}" aria-hidden="true"></ha-icon> ${marked?'✓':'—'}</span>`;
    }).join(' ');
  }
  async markLabel(id,kind,confirmed=true,source='user_confirmation') {
    const result=await window.QuackNfc.request('label_mark',{spool_uuid:id,kind,confirmed,source});
    this.labelStatus=result.labels;
  }
  rememberedFilamentCheck(id) {
    const user = this._hass?.user?.id;
    if (!user) return null;
    const key = 'quack-filament-check-' + user;
    try {
      if (id === null) sessionStorage.removeItem(key);
      else if (id) sessionStorage.setItem(key, id);
      return sessionStorage.getItem(key);
    } catch (_) { return null; }
  }
  filamentCheckMissing(error) {
    return [404, 410].includes(Number(error?.status ?? error?.status_code ?? error?.statusCode));
  }
  hideFilamentCheck() {
    const check = this.filamentCheck;
    if (!check) return;
    clearInterval(check.timer);
    this.filamentCheck = null;
    this.editing = false;
    check.box.remove();
  }
  async openFilamentCheck(id, result, scanned) {
    const box = this.sheet('Filament prüfen', `
      <p data-filament-test hidden>Testmeldung</p>
      <p data-filament-target hidden></p>
      <p data-filament-label hidden>Erwartete Rolle<br><b data-filament-expected></b></p>
      <p data-filament-status role="status">Prüfung wird geladen …</p>
      <p data-filament-scanned hidden></p>
      <p data-filament-instructions hidden>NFC-Tag ans Handy halten oder den QR-Code mit der Handykamera scannen.</p>
      <div data-filament-manual hidden>
        <form><label>Rollen-UUID oder QR-Link<input name="spool" autocomplete="off" autocapitalize="off" spellcheck="false" required></label>
        <button type="submit">Rolle prüfen</button></form>
      </div>
      <p data-filament-next hidden>Die Prüfung ist optional. Nach dem Einlegen direkt am Drucker fortsetzen.</p>`);
    const check = {id, box, result, user: this._hass.user.id};
    this.filamentCheck = check;
    const input = box.querySelector('[name=spool]');
    box.querySelector('form').onsubmit = async event => {
      event.preventDefault();
      try {
        await this.updateFilamentCheck(check, {spool_uuid: decodeSpool(input.value)});
      } catch (error) {
        box.querySelector('.sheet-error').textContent = this.error(error);
      }
    };
    box.querySelector('[data-close]').onclick = async () => {
      const url = new URL(location.href);
      if (url.searchParams.get('filament_check') === id) {
        url.searchParams.delete('filament_check');
        window.history.replaceState(window.history.state, '', url.pathname + url.search + url.hash);
      }
      if (this.rememberedFilamentCheck() === id) this.rememberedFilamentCheck(null);
      this.qrIntent = null;
      this.hideFilamentCheck();
      if (this.isConnected) this.render();
      try {
        await check.request?.catch(() => {});
        if (this._hass?.user?.id === check.user && this.filamentCheck?.id !== id) {
          await this.api('filament_check/' + id, {close: true});
        }
      } catch (_) { /* The server also expires the check. */ }
    };
    check.timer = setInterval(() => this.updateFilamentCheck(check), 2500);
    if (result) this.showFilamentCheck(check);
    else await this.updateFilamentCheck(check, {arm: true});
    if (scanned && this.filamentCheck === check && ['waiting', 'wrong'].includes(check.result?.status)) {
      input.value = scanned;
      await this.updateFilamentCheck(check, {spool_uuid: scanned});
    }
  }
  showFilamentCheck(check) {
    const {box, result} = check;
    const status = result?.status;
    const active = ['waiting', 'wrong'].includes(status);
    const expected = box.querySelector('[data-filament-expected]');
    expected.textContent = result?.expected || '';
    box.querySelector('[data-filament-label]').hidden = !expected.textContent;
    const target = box.querySelector('[data-filament-target]');
    target.textContent = [result?.slot, result?.layer == null ? '' : 'Schicht ' + result.layer].filter(Boolean).join(' · ');
    target.hidden = !target.textContent;
    box.querySelector('[data-filament-test]').hidden = !result?.test;
    box.querySelector('[data-filament-next]').hidden = !result || result.test;
    box.querySelector('[data-filament-instructions]').hidden = !active;
    box.querySelector('[data-filament-manual]').hidden = !active;
    const scanned = box.querySelector('[data-filament-scanned]');
    scanned.hidden = !result?.scanned;
    scanned.textContent = result?.scanned ? 'Gescannt: ' + result.scanned : '';
    box.querySelector('[data-filament-status]').textContent = ({
      waiting: 'Bereit zum optionalen Scan.',
      match: 'Die Rolle stimmt überein.',
      wrong: 'Falsche Rolle gescannt. Bitte die erwartete Rolle prüfen.',
      expired: 'Diese Filamentprüfung ist abgelaufen.',
    })[status] || 'Filamentprüfung derzeit nicht erreichbar.';
    if (active) this.rememberedFilamentCheck(check.id);
    if (['match', 'expired'].includes(status)) {
      clearInterval(check.timer);
      if (this.rememberedFilamentCheck() === check.id) this.rememberedFilamentCheck(null);
    }
  }
  async updateFilamentCheck(check, body) {
    if (this.filamentCheck !== check || (check.request && !body)) return;
    const button = check.box.querySelector('[type=submit]');
    const feedback = check.box.querySelector('.sheet-error');
    if (body) {
      if (button.disabled) return;
      button.disabled = true;
      if (check.request) await check.request.catch(() => {});
      if (this.filamentCheck !== check || ['match', 'expired'].includes(check.result?.status)) {
        button.disabled = false;
        return;
      }
    }
    try {
      check.request = this.api('filament_check/' + check.id, body);
      check.result = await check.request;
      if (this.filamentCheck !== check) return;
      feedback.textContent = '';
      this.showFilamentCheck(check);
    } catch (error) {
      if (this.filamentCheck !== check) return;
      if (this.filamentCheckMissing(error) && !body?.spool_uuid) {
        check.result = {...check.result, status: 'expired'};
        this.showFilamentCheck(check);
      } else {
        feedback.textContent = body?.spool_uuid ? this.error(error) : 'Filamentprüfung derzeit nicht erreichbar.';
      }
    } finally {
      check.request = null;
      if (body) button.disabled = false;
    }
  }
  async processQrIntent() {
    const url = new URL(location.href);
    const user = this._hass?.user?.id;
    const checkRoute = user && ['prints', 'rolls'].includes(this.view)
      && url.pathname === '/dashboard-filament/' + this.view;
    const checkId = checkRoute && url.searchParams.get('filament_check');
    if (this.filamentCheck && (this.filamentCheck.id !== checkId || this.filamentCheck.user !== this._hass?.user?.id)) {
      this.hideFilamentCheck();
    }
    if (!this.isConnected || this.editing || this.busy || window.QuackSlots?.isOpen?.()) return;
    if (uuidPattern.test(checkId) && this.shadowRoot.querySelector('article')) {
      await this.openFilamentCheck(checkId);
      return;
    }
    if (!this.data || this.view !== 'rolls') return;
    const value = url.searchParams.get('spool');
    if(!value){this.qrIntent=null;return;}
    if(url.searchParams.has('nfc_request')||this.qrIntent===value)return;
    this.qrIntent=value;
    const remembered = checkRoute && this.rememberedFilamentCheck();
    if (uuidPattern.test(remembered)) {
      let state;
      try {
        state = await this.api('filament_check/' + remembered);
      } catch (error) {
        if (this.filamentCheckMissing(error)) state = {status: 'expired'};
      }
      if (!this.isConnected || location.href !== url.href || this._hass?.user?.id !== user) {
        this.qrIntent = null;
        return;
      }
      if (!state || ['waiting', 'wrong'].includes(state.status)) {
        url.searchParams.delete('spool');
        url.searchParams.set('filament_check', remembered);
        window.history.replaceState(window.history.state, '', url.pathname + url.search + url.hash);
        let spool;
        try { spool = decodeSpool(value); } catch (_) {}
        await this.openFilamentCheck(remembered, state, spool);
        return;
      }
      if (this.rememberedFilamentCheck() === remembered) this.rememberedFilamentCheck(null);
    }
    if(window.history?.replaceState){url.searchParams.delete('spool');window.history.replaceState(window.history.state,'',url.pathname+url.search+url.hash);}
    try {this.assignRoll(decodeSpool(value));}catch(error){this.message=this.error(error);this.render();}
  }
  rollButton(label, icon, action, id, disabled=false, reason='') {
    const e=escapeHtml;
    const paths={
      plus:"M12 4v16M4 12h16",
      "information-outline":"M12 8v1m0 3v5M12 2a10 10 0 1 0 0 20 10 10 0 0 0 0-20",
      'tray-arrow-down':'M4 15v5h16v-5M12 3v12m-5-5 5 5 5-5',
      pencil:'m4 15 11-11 5 5-11 11H4zm9-9 5 5M4 15l5 5',
      qrcode:'M3 3h6v6H3zm12 0h6v6h-6zM3 15h6v6H3zM15 15h3v3h3v3h-6zM12 3v3m0 6h3m6 0v3M3 12h3m6 6v3',
      nfc:'M4 4h16v16H4zM8 16V8l8 8V8M2 8v8m20-8v8',
      scale:'M12 3v17M6 20h12M4 7h16M6 7l-3 7h6zm12 0-3 7h6z',
      archive:'M4 7h16v13H4zM3 3h18v4H3zM9 11h6',
      'archive-arrow-up':'M4 14v6h16v-6M12 4v12m-5-7 5-5 5 5'
    };
    return `<button class="roll-action" data-action="${e(action)}" data-id="${e(id)}" title="${e(reason ? label + ": " + reason : label)}" aria-label="${e(label)}" ${disabled?'disabled':''}><ha-icon icon="mdi:${e(icon)}" aria-hidden="true"></ha-icon><svg class="icon-fallback" aria-hidden="true" focusable="false" viewBox="0 0 24 24" width="24" height="24" fill="none" stroke="currentColor" stroke-width="1.8" stroke-linecap="round" stroke-linejoin="round"><path d="${paths[icon]||paths['information-outline']}" /></svg></button>`;
  }
  table(head, rows) { return `<div class="scroll"><table><thead><tr>${head.map(h=>`<th>${escapeHtml(h)}</th>`).join('')}</tr></thead><tbody>${rows.join('') || '<tr><td>Keine Einträge</td></tr>'}</tbody></table></div>`; }
  filtered(items) { return items.filter(v=>JSON.stringify(v).toLowerCase().includes(this.query.toLowerCase())); }
  workspaceState(view=this.view) {
    const scope=this._hass?.user?.id||'local';
    window.QuackWorkspaceState ||= {};
    let persisted={};try{if(typeof sessionStorage!=='undefined')persisted=JSON.parse(sessionStorage.getItem('quack-workspace-'+scope)||'{}');}catch(_){}
    const states=window.QuackWorkspaceState[scope] ||= persisted;
    return states[view] ||= {query:'',filters:{archive:'active'},sort:({prints:'date',history:'date'})[view]||'name',direction:['prints','history'].includes(view)?'desc':'asc',page:1,size:25};
  }
  rememberWorkspace() { this.workspaceState().query=this.query||'';try{if(typeof sessionStorage!=='undefined')sessionStorage.setItem('quack-workspace-'+(this._hass?.user?.id||'local'),JSON.stringify(window.QuackWorkspaceState[this._hass?.user?.id||'local']));}catch(_){} }
  setConfig(config) {
    const changed=this.view!==(config.view||'rolls');
    if(this.configured&&changed)this.previousListView=this.view;
    if(this.configured)this.rememberWorkspace();
    if(changed&&this.isConnected){this.data=null;this.consumption=null;this.accountingError='';}
    this.view=config.view||'rolls'; this.query=this.workspaceState().query;this.configured=true;this.appliedRoute=false;
    if(this.isConnected&&!this.editing){this.render();if(changed)void this.refresh();}
  }
  label(value) {
    return ({active:'Aktiv',draft:'Entwurf',completed:'Abgeschlossen',cancelled:'Storniert',failed:'Fehlgeschlagen',discarded:'Verworfen',quack_native:'QuackSlicer-Import',printing:'Druckt',paused:'Pausiert',reserved:'Reserviert',needs_review:'Prüfung nötig',archived:'Archiviert',estimated:'Geschätzt',measured:'Gewogen',unknown:'Unbekannt',quack_provider:'QuackSlicer',printer_observation:'Druckerbeobachtung',unassigned:'Ohne Auftrag',material:'Material',electricity:'Strom',machine_wear:'Maschinenverschleiß',maintenance:'Wartung',repair_reserve:'Reparaturrücklage',design:'Konstruktion',other:'Sonstiges'})[value]||value||'—';
  }
  invoiceLineCopy(line,currency='EUR') {
    if(line.cost_item_uuid)return {description:line.description,detail:`${(line.quantity_milli/1000).toLocaleString('de-DE',{maximumFractionDigits:3})} × ${this.unitCost(line.unit_price_micros,currency)}`};
    const detail={'Calculated from print runtime':'Aus der Drucklaufzeit berechnet','Runtime-based allowance':'Pauschale nach Laufzeit','Order-specific costs':'Auftragsspezifische Kosten'};
    detail['Existing order lump sum']='Bisherige Auftragspauschale';
    return {description:line.category&&line.category!=='material'?this.label(line.category):line.description,detail:detail[line.detail]||line.detail};
  }
  colorFamily(hex) {
    if(!/^#[a-f0-9]{6}$/i.test(hex||''))return 'Unbekannt';
    const rgb=[1,3,5].map(i=>parseInt(hex.slice(i,i+2),16)/255),max=Math.max(...rgb),min=Math.min(...rgb),delta=max-min;
    if(delta<.12)return max>.85?'Weiß':max<.2?'Schwarz':'Grau';
    const [r,g,b]=rgb;let hue=(max===r?(g-b)/delta+(g<b?6:0):max===g?(b-r)/delta+2:(r-g)/delta+4)*60;
    return hue<20||hue>=345?'Rot':hue<45?(max<.65?'Braun':'Orange'):hue<70?'Gelb':hue<170?'Grün':hue<255?'Blau':hue<290?'Violett':'Pink';
  }
  workspaceRows(view=this.view) {
    const d=this.data||{},s=this.workspaceState(view),f=s.filters,customers=d.customers||[],orders=d.orders||[];
    let rows=({rolls:d.spools,slots:d.slots,orders:d.orders,customers:d.customers,prints:d.jobs,history:d.stock_events})[view]||[];
    const customerName=id=>customers.find(c=>c.id===id)?.name||'';
    const orderFor=r=>orders.find(o=>o.id===r.customer_order_uuid);
    const mass=r=>view==='prints'?(r.settlement?.consumption?Object.values(r.settlement.consumption).reduce((a,b)=>a+b,0):null):r.available_mg;
    const slotFor=r=>(d.slots||[]).find(slot=>slot.spool_uuid===r.uuid)?.id||'';
    const searchable=r=>[r.product,r.manufacturer,r.material_type,r.color,this.rollColorFamily(r),r.material_preset,r.uuid,r.id,r.title,r.order_number,r.name,r.email,r.phone,r.contact_name,r.note,r.event_type,r.spool_id,r.job_id,this.label(r.status||r.state),customerName(r.customer_id||orderFor(r)?.customer_id),orderFor(r)?.title,orderFor(r)?.order_number,(d.spools||[]).find(p=>p.uuid===r.spool_id)?.product].join(' ').toLocaleLowerCase('de-DE');
    const query=(view===this.view?this.query:s.query)||'';
    rows=rows.filter(r=>{
      const archived=r.archived||r.status==='archived';
      if(['rolls','orders','customers'].includes(view)&&((f.archive!=='all'&&f.archive!=='archived'&&archived)||(f.archive==='archived'&&!archived)))return false;
      if(query.trim()&&!query.trim().toLocaleLowerCase('de-DE').split(/\s+/).every(term=>searchable(r).includes(term)))return false;
      if(f.material&&r.material_type!==f.material)return false;
      if(f.manufacturer&&r.manufacturer!==f.manufacturer)return false;
      if(f.color&&this.rollColorFamily(r)!==f.color)return false;
      if(f.slot&&(f.slot==='unassigned'?!!slotFor(r):f.slot==='assigned'?!slotFor(r):slotFor(r)!==f.slot))return false;
      if(f.min&&!(mass(r)!=null&&mass(r)>=Number(String(f.min).replace(',','.'))*1000))return false;
      if(f.max&&!(mass(r)!=null&&mass(r)<=Number(String(f.max).replace(',','.'))*1000))return false;
      if(f.quality&&(view==='prints'?r.settlement?.quality||'unknown':r.weight_quality||'unknown')!==f.quality)return false;
      if(f.profile&&(f.profile==='missing'?!!r.material_preset:!r.material_preset))return false;
      if(f.customer&&(r.customer_id||orderFor(r)?.customer_id)!==f.customer)return false;
      if(f.status&&(r.status||r.state)!==f.status)return false;
      if(f.quote&&(f.quote==='missing'?r.quoted_price_micros!=null:r.quoted_price_micros==null))return false;
      if(f.order&&(f.order==='unassigned'?!!r.customer_order_uuid:r.customer_order_uuid!==f.order))return false;
      if(f.printer&&(r.printer||r.printer_id||r.provider||r.source)!==f.printer)return false;
      if(f.from&&String(r.created_at||'').slice(0,10)<f.from)return false;
      if(f.to&&String(r.created_at||'').slice(0,10)>f.to)return false;
      if(f.roll&&r.spool_id!==f.roll)return false;
      if(f.activeOrders){const has=orders.some(o=>o.customer_id===r.id&&!o.archived&&['active','draft'].includes(o.status));if((f.activeOrders==='yes')!==has)return false;}
      return true;
    });
    const ranks={draft:0,active:1,reserved:2,printing:3,needs_review:4,completed:5,failed:6,cancelled:7,archived:8};
    const value=r=>({name:r.uuid?rollDisplayName(r):r.title||r.name||r.id,date:r.created_at,available:mass(r),remaining:r.remaining_mg,material:r.material_type,customer:customerName(r.customer_id||orderFor(r)?.customer_id),quote:r.quoted_price_micros,status:ranks[r.archived?'archived':r.status||r.state]??99,amount:r.delta_mg,slot:slotFor(r),net:this.accounting?.revision===d.revision?this.accounting?.orders?.find(o=>o.uuid===r.id)?.summary?.calculated_invoice_micros:null})[s.sort];
    return rows.slice().sort((a,b)=>{const x=value(a),y=value(b),empty=v=>v==null||v==='';if(empty(x)||empty(y))return empty(x)===empty(y)?String(a.uuid||a.id||a.created_at).localeCompare(String(b.uuid||b.id||b.created_at)):empty(x)?1:-1;
      const cmp=typeof x==='number'&&typeof y==='number'?x-y:String(x).localeCompare(String(y),'de',{numeric:true,sensitivity:'base'});
      return cmp*(s.direction==='desc'?-1:1)||String(a.uuid||a.id||a.created_at).localeCompare(String(b.uuid||b.id||b.created_at));});
  }
  viewLink(view,label,icon='arrow-right',query={}) {
    const params=Object.entries(query).map(([key,value])=>encodeURIComponent(key)+'='+encodeURIComponent(value)).join('&'),url='/dashboard-filament/'+view+(params?'?'+params:'');
    return `<a class="roll-action" href="${escapeHtml(url)}" title="${escapeHtml(label)}" aria-label="${escapeHtml(label)}"><ha-icon icon="mdi:${escapeHtml(icon)}" aria-hidden="true"></ha-icon></a>`;
  }
  button(label,action,id='',disabled=false) {
    const icons={'preheat':'radiator','preheat-refresh':'refresh','preheat-cancel':'cancel','preheat-retry':'restart','preheat-skip':'skip-next','preheat-extend':'timer-plus-outline','nfc-settings':'cellphone-cog','label-nfc-confirm':'check-circle-outline','label-reset':'backup-restore','new-roll':'plus','new-customer':'account-plus','new-order':'clipboard-plus-outline','order-reminder-settings':'bell-outline','mark-paid':'cash-check','cost-statement':'file-document-outline','restart-review':'restart-alert','new-extra-cost':'plus','edit-extra-cost':'pencil','remove-extra-cost':'delete-outline','edit-roll':'pencil','edit-customer':'pencil','edit-order':'pencil','edit-order-status':'progress-clock','edit-order-intake':'note-edit-outline','cost-order':'clipboard-text-search-outline','cost-customer':'account-cash-outline','cost-job':'cash-multiple','assign-order':'clipboard-arrow-right-outline','archive-customer':'archive','archive-order':'archive','open-invoice':'file-document-outline','create-invoice':'file-document-plus-outline','print-document':'printer','download-html':'file-download-outline','download-text':'text-box-outline','clear':'link-off','scan':'qrcode-scan','nfc-link':'cellphone-nfc','nfc-unlink':'cellphone-off','reconcile':'scale','reconcile-provider':'scale','set-print-status':'clipboard-edit-outline','edit-print-status':'clipboard-edit-outline','discard-provider':'cancel','correct-consumption':'pencil','export-recovery':'database-export-outline','roll-details':'information-outline','customer-details':'account-search-outline','slot-pick':'tray-arrow-down','customer-new-order':'clipboard-plus-outline','reset-filters':'filter-remove-outline','prev-page':'chevron-left','next-page':'chevron-right','refresh':'refresh'};
    if(action.startsWith('archive-')){const record=(action.endsWith('order')?this.data?.orders:this.data?.customers)?.find(r=>r.id===id);if(record?.archived)return this.rollButton(label,'archive-arrow-up',action,id,disabled);}
    return this.rollButton(label,icons[action]||'information-outline',action,id,disabled);
  }
  toolbar() {
    const s=this.workspaceState(),f=s.filters,d=this.data||{},e=escapeHtml;
    const unique=(rows,key)=>[...new Set((rows||[]).map(r=>r[key]).filter(Boolean))].sort((a,b)=>String(a).localeCompare(String(b),'de'));
    const select=(key,label,values)=>`<label>${e(label)}<select data-filter="${key}">${this.options([['','Alle'],...values],f[key]||'')}</select></label>`;
    let filters='';
    if(['rolls','orders','customers'].includes(this.view))filters+=select('archive','Archiv',[['active','Ausgeblendet'],['all','Einschließen'],['archived','Nur Archiv']]);
    if(this.view==='rolls'){
      filters+=select('material','Material',unique(d.spools,'material_type').map(v=>[v,v]))+select('manufacturer','Hersteller',unique(d.spools,'manufacturer').map(v=>[v,v]))+select('color','Farbe',[...new Set((d.spools||[]).map(r=>this.rollColorFamily(r)))].sort().map(v=>[v,v]));
      filters+=select('slot','Zuordnung',[['unassigned','Nicht zugeordnet'],['assigned','Im Drucker'],...(d.slots||[]).map(v=>[v.id,v.id])]);
      filters+=`<label>Mind. verfügbar (g)<input data-filter="min" type="text" inputmode="decimal" value="${e(f.min||'')}" placeholder="0"></label><label>Max. verfügbar (g)<input data-filter="max" type="text" inputmode="decimal" value="${e(f.max||'')}" placeholder="Unbegrenzt"></label>`;
      filters+=select('quality','Bestandsqualität',[['measured','Gewogen'],['estimated','Geschätzt'],['unknown','Unbekannt']])+select('profile','Materialprofil',[['present','Eigener Preset'],['missing','Standardauswahl']]);
    }
    if(['orders','prints'].includes(this.view))filters+=select('customer','Kunde',(d.customers||[]).map(c=>[c.id,c.name]));
    if(['orders','prints'].includes(this.view))filters+=select('status','Status',unique(this.view==='orders'?d.orders:d.jobs,this.view==='orders'?'status':'state').map(v=>[v,this.label(v)]));
    if(this.view==='orders')filters+=select('quote','Angebot',[['present','Vorhanden'],['missing','Fehlt']]);
    if(this.view==='prints'){
      filters+=select('order','Auftrag',[['unassigned','Ohne Auftrag'],...(d.orders||[]).map(o=>[o.id,`${(d.customers||[]).find(c=>c.id===o.customer_id)?.name||'—'} · ${o.order_number||''} ${o.title}${o.archived?' · Archiv':''} · ${o.id.slice(0,8)}`])]);
      filters+=select('quality','Verbrauch',[['measured','Gewogen'],['estimated','Geschätzt'],['unknown','Unbekannt']])+select('printer','Drucker / Quelle',[...new Set((d.jobs||[]).map(j=>j.printer||j.printer_id||j.provider||j.source).filter(Boolean))].map(v=>[v,this.label(v)]));
      filters+=`<label>Von<input data-filter="from" type="date" value="${e(f.from||'')}"></label><label>Bis<input data-filter="to" type="date" value="${e(f.to||'')}"></label>`;
    }
    if(this.view==='customers')filters+=select('activeOrders','Offene Aufträge',[['yes','Vorhanden'],['no','Keine']]);
    if(this.view==='history')filters+=select('roll','Rolle',(d.spools||[]).map(r=>[r.uuid,rollDisplayName(r)]));
    const sorts=({rolls:[['name','Rolle'],['material','Material'],['available','Verfügbar'],['remaining','Restbestand'],['slot','Slot']],orders:[['name','Auftrag'],['customer','Kunde'],['status','Status'],['quote','Angebot'],['net','Berechnet (netto)']],customers:[['name','Kunde']],prints:[['date','Datum'],['name','Druck'],['status','Status'],['customer','Kunde'],['available','Verbrauch']],history:[['date','Zeit'],['amount','Bestandsänderung']]})[this.view]||[['name','Name']];
    return `<div class="toolbar"><label class="search-label">Suche<input class="search" placeholder="${({rolls:'Rolle, Material oder Profil',orders:'Auftrag oder Kunde',prints:'Druck, Auftrag oder Kunde',customers:'Kunde oder Kontakt'})[this.view]||'In dieser Ansicht suchen'}" value="${e(this.query)}"></label>${this.button('Filter zurücksetzen','reset-filters')}</div><details class="filters" ${s.filtersOpen?'open':''}><summary><ha-icon icon="mdi:filter-variant" aria-hidden="true"></ha-icon> Filter${Object.entries(f).some(([k,v])=>v&&(k!=='archive'||v!=='active'))?' aktiv':''}</summary><div class="filter-grid">${filters}</div></details><div class="sorting"><label>Sortierung<select data-sort>${this.options(sorts,s.sort)}</select></label><label>Richtung<select data-direction>${this.options([['asc','Aufsteigend'],['desc','Absteigend']],s.direction)}</select></label>${this.continuousView()?'':`<label>Zeilen<select data-size>${this.options([['10','10'],['25','25'],['50','50'],['100','100']],String(s.size))}</select></label>`}</div>`;
  }
  listTable(columns,rows) {
    const e=escapeHtml,s=this.workspaceState();
    return `<div class="scroll workspace-table"><table><thead><tr>${columns.map(([title,key])=>`<th ${key?`aria-sort="${s.sort===key?(s.direction==='asc'?'ascending':'descending'):'none'}"`:''}>${key?`<button class="sort-head" data-sort-key="${key}" title="Nach ${e(title)} sortieren">${e(title)} ${s.sort===key?(s.direction==='asc'?'↑':'↓'):''}</button>`:e(title)}</th>`).join('')}</tr></thead><tbody>${rows.map(cells=>`<tr>${cells.map((cell,i)=>`<td data-label="${e(columns[i][0])}">${cell}</td>`).join('')}</tr>`).join('')||`<tr><td colspan="${columns.length}">Keine passenden Einträge. Filter zurücksetzen oder Archiv einschließen.</td></tr>`}</tbody></table></div>`;
  }
  bindActions(root=this.shadowRoot) {root.querySelectorAll('[data-action]').forEach(b=>b.onclick=()=>this.handle(b.dataset.action,b.dataset.id));}
  orderStatus(order) {
    const states={draft:['pencil-outline','draft'],active:['progress-clock','active'],completed:['check-circle-outline','completed'],cancelled:['close-circle-outline','cancelled']};
    const [icon,state]=states[order?.status]||['help-circle-outline','unknown'],e=escapeHtml;
    return `<span class="order-status order-status-${state}"><ha-icon icon="mdi:${icon}" aria-hidden="true"></ha-icon><span>${e(this.label(order?.status||'unknown'))}</span></span>${order?.archived?'<span class="order-status order-status-archived"><ha-icon icon="mdi:archive-outline" aria-hidden="true"></ha-icon> Archiviert</span>':''}`;
  }
  slotAssignmentStatus(slot) {
    const entry=(this.data?.printer_assignment?.pending||[]).find(item=>item.slot===slot);
    if(!entry)return '';
    const error=entry.confirmation_failed===true;
    const label=error?'Zuweisung nicht bestätigt':entry.processing?'Wartet auf Drucker':'Zuweisung noch nicht bestätigt';
    const detail=error&&entry.message?'<small>'+escapeHtml(entry.message)+'</small>':'';
    return '<div class="slot-assign-status '+(error?'slot-assign-error':'')+'" role="status">'+
      '<ha-icon icon="mdi:'+(error?'alert-circle-outline':'clock-outline')+'" aria-hidden="true"></ha-icon> '+label+detail+'</div>';
  }
  slotRollSummary(r) {
    const e=escapeHtml;
    if(!r)return '<div class="slot-empty"><b>Keine Rolle zugeordnet</b><p>Rolle aus dem Bestand auswählen</p></div>';
    const remaining=r.remaining_mg==null?'Unbekannt':this.grams(r.remaining_mg)+' g';
    return `<div class="slot-roll-summary">${this.spoolGauge(r)}<div class="roll-identity"><span class="roll-brand">${e(r.manufacturer||'Unbekannte Marke')}<span class="roll-material">${e(r.material_type||'—')}</span></span><strong class="roll-product" title="${e(rollDisplayName(r))}">${e(rollDisplayName(r))}</strong><span class="roll-quick"><span class="roll-remaining" title="Restbestand · ${e(this.label(r.weight_quality||'unknown'))}">${e(remaining)}</span>${this.labelBadges(r.uuid)}</span><span class="slot-color">${e(this.rollColorLabel(r))}</span></div></div><small>Verfügbar: ${r.available_mg==null?'Unbekannt':this.grams(r.available_mg)+' g'} · Reserviert: ${r.reserved_mg==null?'Unbekannt':this.grams(r.reserved_mg)+' g'}</small>`;
  }
  spoolGauge(roll) {
    const e=escapeHtml,color=/^#[a-f0-9]{6}$/i.test(roll.color)?roll.color:'#8e9ba9';
    const known=Number.isFinite(roll.remaining_mg)&&roll.remaining_mg>=0&&Number.isFinite(roll.nominal_mg)&&roll.nominal_mg>0;
    const raw=known?roll.remaining_mg/roll.nominal_mg*100:null,percent=known?Math.max(0,Math.min(100,raw)):null;
    const description=known?`${this.grams(roll.remaining_mg)} g von ${this.grams(roll.nominal_mg)} g Nennmenge${raw>100?' · über der Nennmenge':''}`:'Füllstand unbekannt – Restbestand oder Nennmenge fehlt';
    const palette=roll.rainbow_preview?.colors;
    const rainbow=isRainbowPalette(palette);
    const gradientId=e('roll-rainbow-'+roll.uuid);
    const stops=rainbow?[...palette,palette[0]].map((stop,index)=>
      `<stop offset="${index/palette.length}" stop-color="${stop}"/>`).join(''):'';
    const gradient=rainbow?`<defs><linearGradient id="${gradientId}">${stops}</linearGradient></defs>`:'';
    const paint=rainbow?`url(#${gradientId})`:color;
    const colorName=rainbow?'Regenbogen':this.colorFamily(color);
    return `<span class="spool-gauge" role="img" aria-label="${e(colorName+' · '+description)}" title="${e(description)}"><svg viewBox="0 0 56 56" aria-hidden="true">${gradient}<circle class="spool-rim" style="stroke:${paint}" cx="28" cy="28" r="25"/><circle class="spool-track" cx="28" cy="28" r="18"/><circle class="spool-fill" cx="28" cy="28" r="18" pathLength="100" stroke="${paint}" ${known?`stroke-dasharray="${percent} 100"`:'stroke-dasharray="4 4" opacity=".35"'} transform="rotate(-90 28 28)"/><circle class="spool-hub" cx="28" cy="28" r="6"/></svg><span class="spool-percent">${known?Math.round(raw)+'%':'?'}</span></span>`;
  }
  rollColorFamily(roll) {
    return isRainbowPalette(roll.rainbow_preview?.colors)?'Regenbogen':this.colorFamily(roll.color);
  }
  rollColorLabel(roll) {
    const family=this.rollColorFamily(roll);
    return family==='Regenbogen'?family+' · '+roll.rainbow_preview.colors.join(' → '):family+' · '+(roll.color||'—');
  }
  canEditNozzleProfiles(roll) {
    return this.online!==false && this.data?.can_edit===true &&
      Array.isArray(this.data.published_material_profiles) && roll.status!=='archived';
  }
  nozzleContextText(key) {
    const [model,diameter,flow]=key.split('|');
    return [model,diameter.replace('.',',')+' mm',flow==='high_flow'?'High Flow':'Standard'].join(' · ');
  }
  familyMembers(roll) {
    return roll.profile_family_uuid ? this.data.spools.filter(r=>r.profile_family_uuid===roll.profile_family_uuid) : [roll];
  }
  familyLabel(r) {
    return [rollDisplayName(r),r.color,r.status,r.uuid.slice(0,8)].join(' · ');
  }
  familyGroup(roll) {
    if(!this.canEditNozzleProfiles(roll))throw Error('Profilfamilie ist schreibgeschützt.');
    const revision=this.data.revision,request_key=newRequestId(),e=escapeHtml;
    const active=this.data.spools.filter(r=>r.status==='active'&&r.material_type===roll.material_type&&
      r.manufacturer?.trim().toLowerCase()===roll.manufacturer?.trim().toLowerCase());
    const variants=Object.fromEntries(Object.entries(roll.material_profile_variants).map(([k,v])=>[k,v.sha256]));
    const sunlu=roll.manufacturer?.trim().toUpperCase()==='SUNLU'&&roll.material_type==='PLA'&&
      roll.color?.toLowerCase()==='#ffffff'&&['0.4','0.8'].every(d=>
        roll.material_profile_variants['Bambu Lab P2S|'+d+'|high_flow']?.name==='SUNLU PLA Basic @Bambu Lab P2S '+d+' nozzle');
    if(sunlu)for(const d of ['0.2','0.6']){
      const context='Bambu Lab P2S|'+d+'|standard';
      const sources=new Set(active.map(r=>r.material_profile_variants[context]).filter(v=>
        v?.name==='SUNLU PLA Basic @Bambu Lab P2S '+d+' nozzle').map(v=>v.sha256));
      if(sources.size!==1||variants[context]&&!sources.has(variants[context]))
        throw Error('SUNLU Basic für '+this.nozzleContextText(context)+' fehlt oder ist widersprüchlich.');
      variants[context]=[...sources][0];
    }
    const fields='<p>Referenz '+e(this.familyLabel(roll))+'</p>'+active.map(r=>{
      const fixed=r.profile_family_uuid===roll.profile_family_uuid;
      return '<label><input type="checkbox" name="member" value="'+e(r.uuid)+'" '+
        (fixed?'checked disabled':sunlu?'checked':'')+'>'+e(this.familyLabel(r))+'</label>';
    }).join('');
    return this.editor('Rollen zusammenfassen',fields,async form=>{
      const selected=new Set(form.getAll('member'));
      const members=active.filter(r=>r.profile_family_uuid===roll.profile_family_uuid||selected.has(r.uuid));
      const lines=Object.entries(variants).map(([k,v])=>this.nozzleContextText(k)+' · '+v.slice(0,12));
      for(const r of members){
        lines.push(this.familyLabel(r));
        for(const [k,v] of Object.entries(r.material_profile_variants))
          if(variants[k]!==v.sha256)lines.push(this.nozzleContextText(k)+' · '+v.name+' → '+
             (variants[k]?'Konflikt, Ziel gewinnt':'entfällt'));
      }
      if(!window.confirm([...lines,'Gemeinsame Varianten für diese Rollen übernehmen?'].join('\n')))return;
      await this.api('profile_variant',{uuid:roll.uuid,revision,request_key,
        family_plan:{members:members.map(r=>r.uuid),variants}});
      await this.refresh();
    });
  }
  familyEditor(roll) {
    if(!this.canEditNozzleProfiles(roll))throw Error('Profilfamilie ist schreibgeschützt.');
    const revision=this.data.revision,request_key=newRequestId();
    const groups=new Map(this.data.spools.filter(r=>r.material_type===roll.material_type &&
      r.profile_family_uuid!==roll.profile_family_uuid && r.status!=='archived').map(r=>[r.profile_family_uuid,r]));
    const choices=[['','Eigene Kopie aller Varianten'],...[...groups].map(([key,r])=>[key,
      key.slice(0,8)+' · '+this.familyMembers(r).map(m=>this.familyLabel(m)).join(', ')])];
    const fields='<p>'+escapeHtml(this.familyLabel(roll))+'</p><label>Zielfamilie<select name="family">'+
      this.options(choices,'')+'</select></label><p>Die Auswahl ersetzt die gesamte Zuordnung dieser Rolle. Fehlende Varianten bleiben offen.</p>';
    return this.editor('Profilfamilie wechseln',fields,async form=>{
      const target=form.get('family'),other=target?groups.get(target):roll;
      if(!other)throw Error('Zielfamilie neu auswählen.');
      const before=roll.material_profile_variants,after=other.material_profile_variants;
      const label=v=>v?v.name+' · '+v.sha256.slice(0,12)+(v.settings?.pressure_advance?' · K '+v.settings.pressure_advance:''):'fehlt';
      const lines=[...new Set([...Object.keys(before),...Object.keys(after)])].map(k=>
        this.nozzleContextText(k)+'\n'+label(before[k])+' → '+label(after[k])+
        (before[k]&&after[k]&&before[k].sha256!==after[k].sha256?' · Konflikt, Ziel gewinnt':''));
      if(!window.confirm([this.familyLabel(roll),target?'Zielfamilie '+target:'Eigene Kopie',...lines,
        'Diese Zuordnung übernehmen?'].join('\n')))return;
      await this.api('profile_variant',{uuid:roll.uuid,revision,request_key,family_target:target||null});
      await this.refresh();
    });
  }
  nozzleProfiles(roll) {
    const e=escapeHtml,write=this.canEditNozzleProfiles(roll);
    const variants=Object.entries(roll.material_profile_variants||{}).sort(([a],[b])=>{
      const [am,ad,af]=a.split('|'),[bm,bd,bf]=b.split('|');
      return am.localeCompare(bm)||Number(ad)-Number(bd)||af.localeCompare(bf);
    });
    const base=roll.material_profile?.name||roll.material_preset;
    const rows=variants.map(([key,profile])=>{
      const id=roll.uuid+'|'+key;
      const conflict=this.data.spools.some(r=>{
        const other=r.material_profile_variants?.[key];
        return other?.name===profile.name && other.sha256!==profile.sha256;
      });
      const actions=write?this.rollButton('Düsenprofil ändern','pencil','profile-variant-edit',id)
        +this.rollButton('Düsenprofil löschen','delete-outline','profile-variant-delete',id):'';
      return '<div class="nozzle-profile-row"><span><small>'+e(this.nozzleContextText(key))+
        '</small><strong>'+e(profile.name)+' · '+e(profile.sha256.slice(0,12))+(profile.settings?.pressure_advance?' · K '+e(profile.settings.pressure_advance):'')+(conflict?' · Namenskonflikt':'')+'</strong></span><span class="detail-actions">'+actions+'</span></div>';
    }).join('');
    const open=this.expandedNozzleProfiles?.has(roll.uuid);
    return '<details class="nozzle-profiles" data-nozzle-profiles="'+e(roll.uuid)+'" '+(open?'open':'')+
      '><summary><ha-icon icon="mdi:nozzle-outline" aria-hidden="true"></ha-icon> Gespeicherte Düsenprofile ('+variants.length+
      ')</summary><p>Familie '+e(roll.profile_family_uuid)+' · '+
      e(this.familyMembers(roll).map(r=>this.familyLabel(r)).join(', '))+'</p>'+
      (write&&variants.length?this.rollButton('Rollen zusammenfassen','plus','profile-group',roll.uuid):'')+
      (write?this.rollButton('Profilfamilie wechseln','link-variant','profile-family',roll.uuid):'')+(rows||'<p class="muted">Keine düsenspezifischen Profile gespeichert.</p>')+
      (base?'<div class="nozzle-profile-row"><span><small>Allgemeines Profil</small><strong>'+e(base)+'</strong></span></div>':'')+
      (write?this.rollButton('Düsenprofil hinzufügen','plus','profile-variant-add',roll.uuid):'')+'</details>';
  }
  profileVariantEditor(action, id) {
    const [uuid,...parts]=id.split('|');
    const roll=this.roll(uuid);
    if(!roll||!this.canEditNozzleProfiles(roll))throw Error('Düsenprofile sind schreibgeschützt.');
    const key=parts.join('|'),old=roll.material_profile_variants?.[key],e=escapeHtml;
    const add=action==='profile-variant-add',remove=action==='profile-variant-delete';
    if(!add&&!old)throw Error('Die Profilvariante ist nicht mehr vorhanden. Bitte Bestand aktualisieren.');
    const family=type=>type==='ASA+'?'ASA':type;
    const profiles=this.data.published_material_profiles.filter(profile=>family(profile.material_type)===family(roll.material_type));
    const choices=[['','Profil auswählen'],...profiles.map(profile=>[profile.sha256,
      profile.name+' · '+profile.sha256.slice(0,8)])];
    const title=add?'Düsenprofil hinzufügen':remove?'Düsenprofil löschen':'Düsenprofil ändern';
    let fields='<p>'+e(rollDisplayName(roll))+'</p>';
    fields+=add?this.field('printer_model','Druckermodell','','text',true)+this.field('nozzle_diameter','Düsendurchmesser (mm)','','text',true)+
      '<label>Flow<select name="flow_type"><option value="standard">Standard</option><option value="high_flow">High Flow</option></select></label>':
      '<p><b>'+e(this.nozzleContextText(key))+'</b><br>'+e(old.name)+'</p>';
    fields+=remove?'<p>Nur diese Kombination wird entfernt. Andere Profile bleiben gespeichert.</p>':
      '<label>Gespeichertes Profil<select name="source_profile_sha256">'+this.options(choices,old?.sha256||'')+'</select></label>'+
      '<label>Oder Quack-Profilimport (JSON)<input name="material_profile_file" type="file" accept=".json,application/json"></label>';
    const revision=this.data.revision,requestKey=newRequestId();
    let pending=null;
    return this.editor(title,fields,async form=>{
      const model=add?String(form.get('printer_model')||'').trim():parts[0];
      const raw=add?String(form.get('nozzle_diameter')||'').trim().replace(',','.'):parts[1];
      if(!model||model.includes('|')||!/^\d+(?:\.\d+)?$/.test(raw)||!Number.isFinite(Number(raw))||Number(raw)<=0)
        throw Error('Gültiges Druckermodell und positiven Düsendurchmesser eingeben.');
      const diameter=String(Number(raw)),flow=add?String(form.get('flow_type')):parts[2];
      if(add&&roll.material_profile_variants?.[[model,diameter,flow].join('|')])
        throw Error('Diese Kombination existiert bereits. Bitte das vorhandene Profil bearbeiten.');
      const members=this.familyMembers(roll);
      const payload={uuid,revision,request_key:requestKey,
        family_review:{uuid:roll.profile_family_uuid,members:members.map(r=>r.uuid)},
        profile_context:{printer_model:model,nozzle_diameter:diameter,flow_type:flow},expected_profile_sha256:old?.sha256||null};
      const file=form.get('material_profile_file');
      if(!remove&&file?.size){
        if(file.size>262144)throw Error('Die Profildatei ist größer als 256 KB.');
        try {payload.material_profile=JSON.parse(await file.text());}catch(_){throw Error('Ungültige Quack-Profildatei (JSON).');}
      } else {
        const profile=form.get('source_profile_sha256');
        if(!remove&&!profiles.some(entry=>entry.sha256===profile))throw Error('Ein Profil auswählen oder eine Quack-Profildatei hochladen.');
        payload.source_profile_sha256=remove?null:profile;
      }
      if(members.length>1&&!window.confirm([this.nozzleContextText([model,diameter,flow].join('|')),
        ...members.map(r=>this.familyLabel(r)),remove?'Für alle löschen?':'Für alle speichern?'].join('\n')))return;
      const fingerprint=JSON.stringify(payload);
      if(pending&&pending!==fingerprint)throw Error('Speicherstatus unklar. Dieselbe Auswahl erneut prüfen.');
      pending=fingerprint;
      try{
        const result=await this.api('profile_variant',payload);
        await this.refresh();
        return result;
      }catch(error){
        if([400,403,409,422].includes(error.status||error.status_code||error.statusCode))pending=null;
        throw error;
      }
    },{submitLabel:remove?'Profil löschen':'Speichern'});
  }
  rollCards(rows,locked) {
    const e=escapeHtml;this.expandedRolls??=new Set();
    return `<div class="roll-list">${rows.map(r=>{
      const slot=this.data.slots?.find(s=>s.spool_uuid===r.uuid)?.id||'—',archived=r.status==='archived';
      const remaining=r.remaining_mg==null?'Unbekannt':this.grams(r.remaining_mg)+' g';
      return `<details class="roll-card" data-roll="${e(r.uuid)}" ${this.expandedRolls.has(r.uuid)?'open':''}><summary class="roll-summary">${this.spoolGauge(r)}<span class="roll-identity"><span class="roll-brand">${e(r.manufacturer||'Unbekannte Marke')}<span class="roll-material">${e(r.material_type||'—')}</span></span><strong class="roll-product" title="${e(rollDisplayName(r))}">${e(rollDisplayName(r))}</strong><span class="roll-quick"><span class="roll-remaining" title="Restbestand · ${e(this.label(r.weight_quality||'unknown'))}">${e(remaining)}</span><span class="roll-slot" title="Zugeordneter Druckerslot">${e(slot)}</span>${this.labelBadges(r.uuid)}${archived?'<span class="muted">Archiv</span>':''}</span></span><span class="roll-chevron" aria-hidden="true">⌄</span></summary><div class="roll-expanded"><dl><div><dt>Farbe</dt><dd>${e(this.rollColorLabel(r))}</dd></div><div><dt>Verfügbar / reserviert</dt><dd>${r.available_mg==null?'Unbekannt':this.grams(r.available_mg)+' g'} / ${this.grams(r.reserved_mg)} g</dd></div>${r.book_balance_mg<0?`<div><dt>Rechnerischer Bestand</dt><dd>${this.grams(r.book_balance_mg)} g</dd></div>`:''}<div><dt>Nennmenge</dt><dd>${Number.isFinite(r.nominal_mg)&&r.nominal_mg>0?this.grams(r.nominal_mg)+' g':'Unbekannt'}</dd></div><div><dt>Bestandsqualität</dt><dd>${e(this.label(r.weight_quality||'unknown'))}</dd></div><div><dt>Rollenpreis</dt><dd>${this.money(r.material_price_per_kg_micros)}/kg</dd></div><div><dt>Rollen-ID</dt><dd><code>${e(r.uuid)}</code></dd></div></dl><div class="detail-actions">${this.rollButton('Rolle zuordnen','tray-arrow-down','assign-roll',r.uuid,locked||archived||r.remaining_mg===0)}${this.rollButton('Rolle bearbeiten','pencil','edit-roll',r.uuid,!this.canChangeRoll('edit')||archived)}${this.rollButton('Restbestand wiegen','scale','weigh',r.uuid,!this.canChangeRoll('weigh')||archived)}${this.rollButton('QR-Etikett','qrcode','label',r.uuid)}${this.rollButton('NFC schreiben','nfc','nfc-write',r.uuid,locked||!window.QuackNfc?.canWrite(this._hass),'Benötigt die NFC-fähige Companion-App')}${this.button('Rollendetails','roll-details',r.uuid)}${this.rollButton(archived?'Wiederherstellen':'Archivieren',archived?'archive-arrow-up':'archive',archived?'restore':'archive',r.uuid,!this.canChangeRoll('archive'))}</div>${this.nozzleProfiles(r)}${this.rainbowSummary(r)}</div></details>`;
    }).join('')||'<p class="notice">Keine passenden Rollen. Filter zurücksetzen oder Archiv einschließen.</p>'}</div>`;
  }
  rollFilamentProperties(id) {
    const properties=this.data?.filament_properties?.[id];
    const edit=this.data?.can_edit&&this._hass?.user?.is_admin?this.button('Eigenschaften bearbeiten','edit-filament-properties',id):'';
    if(!properties)return edit?`<div class="detail-actions">${edit}</div>`:'';
    const labels=this.data.filament_property_labels||{},e=escapeHtml;
    const fields=[['Produktvariante',properties.product_variant_name],['Produktlinie',properties.series],['Farbname',properties.color_label],
      ...FILAMENT_FILTERS.map(([key,label])=>[label,labels[key]?.[properties[key]||'unknown']||'Unbekannt'])];
    const palette=(properties.palette||[]).filter(isRainbowColor).map(color=>`<span><i class="swatch" style="background:${color}" aria-hidden="true"></i>${color}</span>`).join('');
    return `<section class="filament-properties" aria-label="Materialeigenschaften"><h3>Materialeigenschaften</h3><dl>${fields.filter(([,value])=>value).map(([label,value])=>`<div><dt>${e(label)}</dt><dd>${e(value)}</dd></div>`).join('')}</dl>${palette?`<p class="filament-palette" aria-label="Verlaufstöne">${palette}</p>`:''}${edit?`<div class="detail-actions">${edit}</div>`:''}</section>`;
  }
  updateFilamentProperties(catalog) {
    if(this.data){
      this.data.filament_properties=catalog.rolls;
      this.data.filament_property_labels=catalog.choices;
    }
  }
  async editFilamentProperties(id) {
    const roll=this.roll(id);
    if(!roll)return;
    const catalog=await this.api('workspace/filament-properties');
    const current=catalog.rolls[id]||{},e=escapeHtml;
    const fields=FILAMENT_FILTERS.map(([key,label])=>{
      const options=Object.entries(catalog.choices[key]);
      if(key!=='color_type')options.push(['__new__','Neuen Wert anlegen …']);
      return `<label>${label}<select name="${key}" data-edit-trait>${this.options(options,current[key]||'unknown')}</select></label>${key!=='color_type'?`<label data-new-trait="${key}" hidden>Neuer Wert für ${e(label)}<input name="new_${key}" maxlength="80" disabled></label>`:''}`;
    }).join('');
    const overlay=this.editor('Materialeigenschaften bearbeiten',`<p>${e(rollDisplayName(roll))}</p>${fields}`,async form=>{
      const values={},newValues={};
      for(const [key] of FILAMENT_FILTERS){
        const value=form.get(key);
        values[key]=value==='__new__'?'unknown':value;
        if(value==='__new__')newValues[key]=form.get('new_'+key);
      }
      return this.api('workspace/filament-properties',{action:'save-roll',revision:catalog.revision,roll:id,values,new_values:newValues});
    },{showSubmitText:true,onSaved:catalog=>{this.updateFilamentProperties(catalog);this.rollDetails(id);}});
    for(const select of overlay.querySelectorAll('[data-edit-trait]')){
      const label=overlay.querySelector(`[data-new-trait="${select.name}"]`);
      if(!label)continue;
      const input=label.querySelector('input');
      select.onchange=()=>{
        const isNew=select.value==='__new__';
        label.hidden=!isNew;input.disabled=!isNew;input.required=isNew;
        if(isNew)input.focus();
      };
    }
  }
  async editFilamentCatalog() {
    const catalog=await this.api('workspace/filament-properties');
    const editable=FILAMENT_FILTERS.filter(([key])=>key!=='color_type');
    const fields=`<label>Eigenschaft<select name="field">${this.options(editable,'effect')}</select></label>
      <label>Eigener Wert<select name="value"></select></label>
      <label>Bezeichnung<input name="name" maxlength="80" required></label>
      <p class="note" data-trait-options></p>
      <details data-trait-delete hidden><summary>Eigenen Wert löschen</summary><button type="button" data-delete-trait>Wert löschen</button></details>`;
    const overlay=this.editor('Eigenschaften verwalten',fields,form=>this.api('workspace/filament-properties',{
      action:'save-choice',revision:catalog.revision,field:form.get('field'),id:form.get('value'),name:form.get('name')
    }),{showSubmitText:true,onSaved:result=>{this.updateFilamentProperties(result);this.render();}});
    const field=overlay.querySelector('[name=field]'),value=overlay.querySelector('[name=value]'),name=overlay.querySelector('[name=name]');
    const remove=overlay.querySelector('[data-trait-delete]');
    const sync=()=>{
      name.value=catalog.custom[field.value]?.[value.value]||'';
      remove.hidden=!value.value;remove.open=false;
    };
    field.onchange=()=>{
      value.innerHTML=this.options([['','Neuen Wert anlegen'],...Object.entries(catalog.custom[field.value]||{})],'');
      overlay.querySelector('[data-trait-options]').textContent='Verfügbare Werte: '+Object.values(catalog.choices[field.value]).join(', ');
      sync();
    };
    value.onchange=sync;
    const button=remove.querySelector('button');
    button.onclick=async()=>{
      button.disabled=true;
      try{
        const result=await this.api('workspace/filament-properties',{action:'delete-choice',revision:catalog.revision,field:field.value,id:value.value});
        this.updateFilamentProperties(result);
        overlay.querySelector('.cancel').click();
      }catch(error){overlay.querySelector('.form-error').textContent=this.error(error);button.disabled=false;}
    };
    field.onchange();
  }
  rollDetails(id) {
    const r=this.roll(id);if(!r)return;const e=escapeHtml,locked=!this.data.can_edit||this.online===false,archived=r.status==='archived';
    const box=this.sheet(rollDisplayName(r),`<p>${e(r.manufacturer)} · ${e(r.material_type)} · ${e(this.label(r.status))}</p><p><b>${r.remaining_mg==null?'Unbekannt':this.grams(r.remaining_mg)+' g'} Restbestand</b> · ${r.available_mg==null?'Unbekannt':this.grams(r.available_mg)+' g'} verfügbar · ${this.grams(r.reserved_mg)} g reserviert<br>${e(this.label(r.weight_quality))} · ${this.money(r.material_price_per_kg_micros)}/kg</p><p>Materialprofil: ${e(materialProfileLabel(r))}</p><p>Druckerersatz: ${e(r.bambu_material||'Nicht konfiguriert')} · ${e(r.color)}</p><p><code>${e(id)}</code></p><div class="detail-actions">${this.rollButton('Rolle zuordnen','tray-arrow-down','assign-roll',id,locked||archived||r.remaining_mg===0)}${this.rollButton('Rolle bearbeiten','pencil','edit-roll',id,!this.canChangeRoll('edit')||archived)}${this.rollButton('Restbestand wiegen','scale','weigh',id,!this.canChangeRoll('weigh')||archived)}${this.rollButton('QR-Etikett','qrcode','label',id)}${this.rollButton('NFC schreiben','nfc','nfc-write',id,locked||!window.QuackNfc?.canWrite(this._hass),'Benötigt die NFC-fähige Companion-App')}${this.rollButton(archived?'Wiederherstellen':'Archivieren',archived?'archive-arrow-up':'archive',archived?'restore':'archive',id,!this.canChangeRoll('archive'))}${this.viewLink('history','Bestandsverlauf','history',{roll:id})}${this.button('NFC-Schreiben bestätigen','label-nfc-confirm',id,locked)}${this.button('NFC-Bestätigung zurücksetzen','label-reset',id,locked)}</div>`);
    const properties=this.rollFilamentProperties(id);
    if(properties)box.querySelector('.sheet-body p').insertAdjacentHTML('afterend',properties);
    this.bindActions(box);
  }
  customerDetails(id) {
    const c=this.data.customers.find(r=>r.id===id);if(!c)return;const e=escapeHtml,orders=this.data.orders.filter(o=>o.customer_id===id),locked=!this.data.can_edit||this.online===false;
    const box=this.sheet(c.name,`<p>${e(c.contact_name)}<br>${e(c.email)}<br>${e(c.phone)}</p><p>${e(c.notes)}</p><div class="detail-actions">${this.button('Auftrag für diesen Kunden anlegen','customer-new-order',id,locked||c.archived)}${this.button('Kunde bearbeiten','edit-customer',id,locked||c.archived)}${this.button('Kosten des Kunden','cost-customer',id)}${this.button(c.archived?'Kunde wiederherstellen':'Kunde archivieren','archive-customer',id,locked)}${this.viewLink('orders','Aufträge dieses Kunden','clipboard-list-outline',{customer:id})}</div><h3>Aufträge (${orders.length})</h3>${this.table(['Auftrag','Status','Öffnen'],orders.map(o=>`<tr><td>${e(o.title)}<small>${e(o.order_number)}</small></td><td>${this.orderStatus(o)}</td><td>${this.button('Auftrag öffnen','cost-order',o.id)}</td></tr>`))}`);this.bindActions(box);
  }
  recordEditor(action,id) {
    if(action==='new-order')return this.quickOrderEditor();
    const d=this.data,e=escapeHtml,kind=action.includes('customer')?'customer':'order',rows=kind==='customer'?d.customers:d.orders,r=rows.find(v=>v.id===id)||{},revision=d.revision,requestKey=newRequestId();
    if(!d.can_edit||this.online===false)throw Error('Bestand ist schreibgeschützt');
    if(action.startsWith('archive')){this.editor(r.archived?'Wiederherstellen':'Archivieren',`<p>${e(r.name||r.title)}</p><p>Verlauf und gespeicherte Rechnungen bleiben erhalten.</p>`,()=>this.action(kind,{uuid:id,archive:!r.archived,revision,request_key:requestKey}));return;}
    if(r.archived)throw Error('Vor dem Bearbeiten wiederherstellen');
    let fields='';
    if(kind==='customer')for(const [name,label] of [['name','Name'],['contact_name','Kontaktperson'],['email','E-Mail'],['phone','Telefon'],['notes','Notizen']])fields+=this.field(name,label,r[name]||'','text',name==='name');
    else {
      fields=`<label>Kunde<select name="customer_id" required>${this.options(d.customers.filter(c=>!c.archived||c.id===r.customer_id).map(c=>[c.id,c.name]),r.customer_id)}</select></label>`;
      fields+=this.field('title','Auftragstitel',r.title||'','text',true);
      fields+='<details><summary>Preise & Abrechnung</summary>';
      for(const [n,l] of [['quoted_price_micros','Angebot (EUR)'],['invoice_amount_micros','Erfasster Rechnungsbetrag (EUR)'],['design_hourly_rate_micros','Konstruktion (EUR/Stunde)'],['other_cost_micros','Sonstige Kosten gesamt inkl. Positionen (EUR)']])fields+=this.field(n,l,r[n]==null?(n==='design_hourly_rate_micros'?'45':n==='other_cost_micros'?'0':''):r[n]/1e6,'number');
      fields+=this.field('design_time_seconds','Konstruktionszeit (Minuten)',(r.design_time_seconds||0)/60,'number')+this.field('discount_basis_points','Rabatt (%)',(r.discount_basis_points||0)/100,'number');
      for(const n of ['material','electricity','machine_wear','maintenance','repair_reserve','design','other'])fields+=`<label><input type="checkbox" name="bill_${n}" ${r['bill_'+n]!==0?'checked':''}> ${e(this.label(n))} berechnen</label>`;
      fields+='</details>';
    }
    this.editor(kind==='order'?'Auftrag bearbeiten':id?'Kunde bearbeiten':'Neuer Kunde',fields,async form=>{
      const data={revision,request_key:requestKey};if(id)data.uuid=id;
      for(const [n,v] of form.entries())data[n]=String(v);
      if(kind==='order'){
        if(!String(form.get('title')||'').trim())throw Error('Auftragstitel eingeben');
        if(String(form.get('title')).length>256)throw Error('Der Auftragstitel ist zu lang.');
        const minutes=String(form.get('design_time_seconds')||'0').replace(',','.'),discount=String(form.get('discount_basis_points')||'0').replace(',','.');
        if(!/^\d+(\.\d+)?$/.test(minutes)||Number(minutes)*60>1e12)throw Error('Gültige nichtnegative Konstruktionszeit eingeben');
        if(!/^\d+(\.\d+)?$/.test(discount)||Number(discount)>100)throw Error('Rabatt zwischen 0 und 100 Prozent eingeben');
        for(const n of ['quoted_price_micros','invoice_amount_micros','design_hourly_rate_micros','other_cost_micros']){const value=String(form.get(n)||'').trim().replace(',','.');if(value&&!/^\d+(\.\d{1,6})?$/.test(value))throw Error('Gültigen positiven Betrag eingeben');data[n]=value===''?(n.includes('price')||n.includes('invoice')?null:0):Math.round(Number(value)*1e6);}
        data.design_time_seconds=Math.round(Number(minutes)*60);data.discount_basis_points=Math.round(Number(discount)*100);
        for(const n of ['material','electricity','machine_wear','maintenance','repair_reserve','design','other'])data['bill_'+n]=form.has('bill_'+n);
        if(!data.customer_id)throw Error('Kunde auswählen');
      }
      return this.action(kind,data);
    });
  }
  continuousView() {return ['rolls','orders','prints','customers','history'].includes(this.view);}
  resetListPosition(state) {
    state.visible=50;
    state.resetScroll=true;
    this.listObserver?.disconnect();
  }
  bindContinuousList(state, total, position) {
    const viewport=this.shadowRoot.querySelector('[data-continuous-list]');
    if(!viewport)return;
    const reset=state.resetScroll;
    delete state.resetScroll;
    if(position&&!reset){viewport.scrollTop=position.top;viewport.scrollLeft=position.left;}
    const sentinel=this.shadowRoot.querySelector('[data-list-sentinel]');
    if(!sentinel||typeof IntersectionObserver!=='function')return;
    const extend=()=>{
      if(this.shadowRoot.querySelector('[data-list-sentinel]')!==sentinel)return;
      this.listObserver.disconnect();
      const start=state.visible||50, end=Math.min(total,start+50);
      const selector=this.view==='rolls'?'.roll-list':'tbody';
      const list=viewport.querySelector(selector);
      if(!list||start>=end)return;
      const fragment=document.createElement('template');
      const rows=this.workspaceRows().slice(start,end);
      fragment.innerHTML=this.renderWorkspaceList(rows,!this.data?.can_edit||this.online===false);
      const added=fragment.content.querySelector(selector);
      this.bindActions(added);
      const expanded=this.expandedRolls??=new Set();
      added.querySelectorAll('[data-roll]').forEach(row=>row.ontoggle=()=>{
        if(row.open)expanded.add(row.dataset.roll);else expanded.delete(row.dataset.roll);
      });
      list.append(...added.children);
      state.visible=end;
      if(end<total)this.listObserver.observe(sentinel);
      else sentinel.remove();
    };
    viewport.onscroll=()=>{
      if(viewport.scrollHeight-viewport.clientHeight-viewport.scrollTop<180)extend();
    };
    this.listObserver=new IntersectionObserver(entries=>{
      if(entries.some(entry=>entry.target===sentinel&&entry.isIntersecting))extend();
    },{root:viewport,rootMargin:'0px 0px 180px 0px'});
    this.listObserver.observe(sentinel);
  }
  renderWorkspaceList(page,locked) {
    const d=this.data,e=escapeHtml;
    const intents=this.view==='orders'?this.orderStatusIntents():{};
    if(this.view==='rolls')return '<div class="roll-list-head"><span>Rolle</span><span>Bestand / Slot</span></div>'+this.rollCards(page,locked);
    if(this.view==='orders')return this.listTable([['Auftrag','name'],['Kunde','customer'],['Status','status'],['Angebot','quote'],['Berechnet (netto)','net'],['Aktionen','']],page.map(o=>{const intent=intents[o.id];const cost=this.accounting?.revision===d.revision?this.accounting.orders?.find(c=>c.uuid===o.id):null;return [`<b>${e(o.title)}</b><small>${e(o.order_number||'')}${o.archived?' · Archiviert':''}</small>${o.due_date?`<small>Fällig am ${this.orderDateLabel(o.due_date)}</small>`:''}`,e(d.customers?.find(c=>c.id===o.customer_id)?.name||'Unbekannter Kunde'),`${this.orderStatus(o)}${intent?`<small role="status">${e(intent.problem||'Statusänderung wartet')}</small>`:''}`,o.quoted_price_micros==null?'<span class="muted">Fehlt</span>':this.money(o.quoted_price_micros,o.currency),cost?this.costAmount(cost,'calculated_invoice_micros'):`<span class="muted">${e(this.accountingError||'Wird geladen …')}</span>`,this.button('Auftrag öffnen','cost-order',o.id)+this.button('Auftragsstatus ändern','edit-order-status',o.id,locked||o.archived)];}));
    if(this.view==='customers')return this.listTable([['Kunde','name'],['Kontakt',''],['Offene Aufträge',''],['Aktionen','']],page.map(c=>[`<b>${e(c.name)}</b>${c.archived?'<small>Archiviert</small>':''}`,`${e(c.contact_name||'—')}<small>${e(c.email)} ${e(c.phone)}</small>`,String((d.orders||[]).filter(o=>o.customer_id===c.id&&!o.archived&&['active','draft'].includes(o.status)).length),`${this.button('Kundendetails','customer-details',c.id)}${this.button('Auftrag für diesen Kunden anlegen','customer-new-order',c.id,locked||c.archived)}`]));
    if(this.view==='prints')return this.listTable([['Druck','name'],['Zeit','date'],['Status','status'],['Verbrauch','available'],['Auftrag / Kunde','customer'],['Aktionen','']],page.map(j=>{const o=d.orders?.find(o=>o.id===j.customer_order_uuid);return [`<b>${e(j.name)}</b><small>${e(this.label(j.source))}</small>`,e(j.created_at?new Date(j.created_at).toLocaleString('de-DE'):'—'),`<span class="badge">${e(this.label(j.state))}</span>${j.status_manually_set?'<small>Manuell korrigiert</small>':''}${this.preheatSummary(j.uuid)}`,j.settlement?`${this.grams(Object.values(j.settlement.consumption||{}).reduce((a,b)=>a+b,0))} g<small>${e(this.label(j.settlement.quality))}${j.settlement.estimation?' · automatisch':''}${j.settlement.corrected?' · korrigiert':''}</small>`:'<span class="muted">Unbekannt / offen</span>',`${e(o?.title||'Ohne Auftrag')}<small>${e(d.customers?.find(c=>c.id===o?.customer_id)?.name||'')}</small>`,`${this.button('Auftrag ändern','assign-order',j.uuid,locked||o?.archived)}${this.button('Druckkosten','cost-job',j.uuid)}${this.button('Status ändern','edit-print-status',j.uuid,locked)}${j.source==='quack_provider'&&!j.settlement?this.button('Verbrauch abschließen','set-print-status',j.uuid,locked):''}${j.settlement&&Object.keys(j.settlement.consumption||{}).length&&j.source==='quack_provider'?this.button('Verbrauch korrigieren','correct-consumption',j.uuid,locked):''}${j.can_discard_provider?this.button('Übertragung abgebrochen – Druck nicht gestartet','discard-provider',j.uuid,locked):''}${j.stockless_attempt&&j.state==='reserved'&&!j.settlement?this.button('Nicht gestarteten Druck freigeben','release-stockless',j.uuid,locked):''}${j.can_reconcile_provider?this.button('Verbrauch prüfen','reconcile-provider',j.uuid,locked):(j.inventory_state||j.state)==='needs_review'&&(j.source==='printer_observation'||(j.stockless_attempt&&['finish','failed'].includes(j.observed_outcome)))?this.button('Verbrauch prüfen','reconcile',j.uuid,locked):''}`];}));
    if(this.view==='history')return this.listTable([['Zeit','date'],['Rolle','name'],['Änderung','amount'],['Grund / Druck','']],page.map(r=>[e(new Date(r.created_at).toLocaleString('de-DE')),e(rollDisplayName(this.roll(r.spool_id))||r.spool_id),this.grams(r.delta_mg)+' g',`${e(this.label(r.event_type))}<small>${e(r.note)} · ${e(r.job_id)}</small>`]));
    return '';
  }
  render() {
    this.listObserver?.disconnect();
    const viewport=this.shadowRoot.querySelector('[data-continuous-list]');
    const position=viewport&&!this.previousListView?{top:viewport.scrollTop,left:viewport.scrollLeft}:null;
    delete this.previousListView;
    const prior=this.shadowRoot.querySelector('.search'),selection=prior&&this.shadowRoot.activeElement===prior?[prior.selectionStart,prior.selectionEnd,prior.selectionDirection]:null;
    const focused=this.shadowRoot.activeElement,focusFilter=focused?.dataset?.filter,filterSelection=focusFilter&&focused.setSelectionRange?[focused.selectionStart,focused.selectionEnd]:null;
    const scan=this.shadowRoot.querySelector('#scan'),slot=this.shadowRoot.querySelector('#slot');if(scan)this.scanText=scan.value;if(slot)this.slotChoice=slot.value;
    const d=this.data,e=escapeHtml,s=this.workspaceState(),locked=!d?.can_edit||this.online===false;
    const priorFilters=this.shadowRoot.querySelector('.filters');if(priorFilters)s.filtersOpen=priorFilters.open;
    for(const [selector,key] of [['.tools','toolsOpen'],['.scan-tools','scanOpen']]){const prior=this.shadowRoot.querySelector(selector);if(prior)s[key]=prior.open;}
    const views={rolls:'Rollen',slots:'Drucker & Slots',orders:'Aufträge',prints:'Drucke',customers:'Kunden',history:'Bestandsverlauf',sync:'Synchronisierung',costs:'Kostenübersicht',consumption:'Verbrauch'};
    const continuous=this.continuousView();let listTotal=0;
    const titles=views[this.view]||'Rollen';let content='<p>Verbindung zum Materialbestand wird aufgebaut …</p>',top='',paging='';
    if(this.view==='consumption')content=this.renderConsumption();
    else if(!d&&this.view==='rolls'&&this.online!==false){
      content='<div class="continuous-list" aria-busy="true"><div class="roll-list-head"><span>Rolle</span><span>Bestand / Slot</span></div><p><span class="workspace-skeleton"></span></p></div>';
    }
    else if(!d&&WORKSPACE_COLUMNS[this.view]){
      const columns=WORKSPACE_COLUMNS[this.view];
      const placeholder=this.online===false?'Daten derzeit nicht erreichbar':'<span class="workspace-skeleton"></span>';
      content='<div class="continuous-list">'+this.listTable(columns,[columns.map((_,i)=>this.online===false&&i!==0?'':placeholder)])+'</div>';
    }else if(!d&&this.online!==false){
      content='<p aria-busy="true" aria-label="Daten werden geladen"><span class="workspace-skeleton"></span></p>';
    }else if(d){
      this.rememberWorkspace();
      if(!this.appliedRoute){const url=new URL(location.href);for(const key of ['customer','order','roll'])if(url.searchParams.has(key))s.filters[key]=url.searchParams.get(key);this.appliedRoute=true;}
      const rows=this.workspaceRows(),total=rows.length;listTotal=total;
      const pages=Math.max(1,Math.ceil(total/s.size));s.page=Math.min(Math.max(1,s.page),pages);
      const visible=typeof IntersectionObserver==='function'?(s.visible||50):total;
      const page=continuous?rows.slice(0,visible):rows.slice((s.page-1)*s.size,s.page*s.size);
      if(!continuous&&!['slots','sync','costs'].includes(this.view))paging=`<div class="pagination"><span>${total} Treffer · Seite ${s.page} von ${pages}</span><div>${this.button('Vorherige Seite','prev-page','',s.page===1)}${this.button('Nächste Seite','next-page','',s.page===pages)}</div></div>`;
      if(continuous){
        content=this.renderWorkspaceList(page,locked);
        if(this.view==='rolls'){
        top=this.button('Neue Rolle','new-roll','',!this.canCreateRoll());
        if(this._hass?.user?.is_admin&&d.can_edit)top+=this.rollButton('Eigenschaften verwalten','tag-outline','filament-property-catalog','');
        }else if(this.view==='orders'){
          const openOrders=(d.orders||[]).filter(order=>!order.archived&&['draft','active'].includes(order.status)).length;
        top=this.button('Neuer Auftrag','new-order','',locked)+this.button('Erinnerungsplan für offene Aufträge','order-reminder-settings','',locked)+`<span>${openOrders===1?'1 offener Auftrag':`${openOrders} offene Aufträge`}</span>`;
        }else if(this.view==='customers'){
        top=this.button('Neuer Kunde','new-customer','',locked);
        }
      }else if(this.view==='slots'){
        const linked=this.scanText??new URL(location.href).searchParams.get('spool')??'';
        content=`<div class="slot-grid">${(d.slots||[]).map(slot=>{const r=this.roll(slot.spool_uuid);return `<section class="slot-card"><h3>${e(slot.id)}</h3>${this.slotAssignmentStatus(slot.id)}${this.slotRollSummary(r)}<small>Materialprofil: ${e(r?materialProfileLabel(r):'—')}</small><small>Druckerersatz: ${e(r?.bambu_material||'Nicht konfiguriert')}</small>${this.button('Rolle für '+slot.id+' auswählen','slot-pick',slot.id,locked)}${this.button('Zuordnung für '+slot.id+' aufheben','clear',slot.id,locked||!r)}${r?this.button('Rollendetails','roll-details',r.uuid):''}</section>`;}).join('')}</div><details class="scan-tools"><summary><ha-icon icon="mdi:qrcode-scan" aria-hidden="true"></ha-icon> QR / NFC & Handy</summary><p>QR-Code scannen oder Rollen-UUID einfügen. Die Zuordnung wird erst nach Prüfung gespeichert.</p><label>Rollen-UUID oder QR-Link<input id="scan" value="${e(linked)}" placeholder="UUID oder QR-Link"></label><label>Slot<select id="slot" aria-label="Slot"><option value="" ${!this.slotChoice?'selected':''}>Slot auswählen</option>${(d.slots||[]).map(s=>`<option ${s.id===this.slotChoice?'selected':''}>${e(s.id)}</option>`).join('')}</select></label>${this.button('Zuordnung prüfen','scan','',locked)}<p>NFC-Scans werden deinem Konto zugeordnet. Ohne festes Gerät sind Mehrfachanzeigen möglich.</p>${this.button('NFC-Standardgerät','nfc-settings','',locked||!window.QuackNfc?.request)}${this.button('Dieses Handy verknüpfen','nfc-link','',locked||!this._hass?.auth?.external||!window.QuackNfc?.request)}${this.button('Handyverknüpfung aufheben','nfc-unlink','',locked||!this._hass?.auth?.external||!window.QuackNfc?.request)}</details>`;
      }else if(this.view==='costs'){
        content='<p>Kosten und Rechnungen öffnen direkt am Auftrag.</p>'+this.listTable([['Auftrag',''],['Öffnen','']],(d.orders||[]).map(o=>[e(o.title),this.button('Auftrag öffnen','cost-order',o.id)]));
      }else{
        content=`<p>Bestandsführung: Home Assistant · Revision ${e(d.revision)}</p><p>${d.spools?.length||0} Rollen · ${d.customers?.length||0} Kunden · ${d.orders?.length||0} Aufträge · ${d.jobs?.length||0} Drucke</p><p>Letzte Quack-Übertragung: ${e(d.last_quack_sync||'Noch keine Verbindung')}</p><p>Rollen mit Standardauswahl: ${(d.spools||[]).filter(r=>!r.material_preset).length}</p><p>Bestandsbeobachter: ${e(d.observer_status||'Nicht konfiguriert')}</p><p>Import: ${e(d.import_source?.imported_at||'Keiner')}</p><p class="note">Materialprofile werden nur bei ausdrücklicher Synchronisierung übertragen. Bei unterbrochener Verbindung sind Änderungen gesperrt.</p>${this.button('Wiederherstellungsdaten exportieren','export-recovery','',locked)}<p class="note">Enthält Bestand, Materialprofile und bestätigte Vorgänge ohne Zugangsdaten. Export privat aufbewahren.</p>`;
      }
      if(continuous){
        const more=page.length<total;
        paging='<p class="list-count" role="status">'+total+' Treffer</p>';
        content='<div class="continuous-list" data-continuous-list tabindex="0" role="region" aria-label="'+
          e(titles)+'">'+content+(more?'<div class="list-sentinel" data-list-sentinel aria-hidden="true"></div>':'')+'</div>';
      }
      const linked=new URL(location.href).searchParams.get('spool');if(linked&&this.view==='rolls'&&!this.rememberedFilamentCheck()){let r;try{r=this.roll(decodeSpool(linked));}catch(_){}content=`<div class="notice">${r?e(rollDisplayName(r))+' · '+e(this.label(r.status)):'Unbekannte Rollen-UUID'} ${r?this.button('Slot auswählen','select-slot',r.uuid,locked||r.status==='archived'||r.remaining_mg===0):''}</div>`+content;}
    }
    if(d?.restart_reviews?.length)content=`<section class="notice" role="status"><b>Druckprüfung nach HA-Neustart</b><p>Zuordnung oder Verbrauch ist noch offen.</p>${d.restart_reviews.map(review=>`<div>${e(review.name)} ${this.button('Druck nach HA-Neustart prüfen','restart-review',review.job_uuid,locked)}</div>`).join('')}</section>`+content;
    this.shadowRoot.innerHTML=`<style>${WORKSPACE_CSS}${ORDER_INTAKE_CSS}${WORKSPACE_ASYNC_CSS}${CONSUMPTION_BASE_CSS}
        .continuous-list{max-block-size:clamp(16rem,60dvh,52rem);overflow:auto;overflow-anchor:none;scrollbar-gutter:stable;border:1px solid var(--workspace-border);border-radius:var(--ha-card-border-radius,12px)}
        .continuous-list .workspace-table{margin-top:0;overflow:visible}
        .continuous-list table{display:table;border-collapse:separate;border-spacing:0;min-width:40rem}
        .continuous-list thead{display:table-header-group}
        .continuous-list tbody{display:table-row-group}
        .continuous-list tr{display:table-row;padding:0}
        .continuous-list td,.continuous-list th{display:table-cell;padding:8px 10px}
        .continuous-list td{border-bottom:1px solid var(--workspace-border)}
        .continuous-list td:before{display:none;content:none}
        .continuous-list th,.roll-list-head{position:sticky;top:0;z-index:2;background:var(--workspace-panel);border-bottom:1px solid var(--workspace-border)}
        .roll-list-head{display:flex;justify-content:space-between;gap:8px;padding:8px 12px;font-weight:600}
        .continuous-list .roll-list{padding:6px;margin:0}
        .slot-assign-status{margin:0 0 10px;color:var(--secondary-text-color);font-size:.875rem}
        .slot-assign-status ha-icon{--mdc-icon-size:16px}
        .slot-assign-error{color:var(--error-color,#ff9292)}
        .list-sentinel{block-size:1px}
        .nozzle-profiles{border-top:1px solid var(--workspace-border);margin-top:12px;padding:8px 0}
        .nozzle-profiles summary{display:flex;align-items:center;gap:6px;min-height:44px;cursor:pointer;font-weight:600}
        .nozzle-profiles summary:after{content:"+";margin-inline-start:auto}
        .nozzle-profiles[open]>summary:after{content:"−"}
        .nozzle-profile-row{display:flex;align-items:center;justify-content:space-between;gap:8px;border-block-start:1px solid var(--workspace-border);padding:8px 0}
        .nozzle-profile-row>span:first-child{min-width:0;overflow-wrap:anywhere}
        .nozzle-profile-row strong,.nozzle-profile-row small{display:block}
        .nozzle-profile-row small{color:var(--secondary-text-color)}
        .list-count{font-size:.875rem;color:var(--secondary-text-color);margin:8px 0}
        .slot-card{min-width:0}.slot-card h3{margin:0 0 14px}.slot-roll-summary{display:grid;grid-template-columns:56px minmax(0,1fr);gap:12px;margin-bottom:14px;align-items:center}.slot-roll-summary .roll-product{white-space:normal;overflow-wrap:anywhere}.slot-color{font-size:11px;color:var(--secondary-text-color,#b0bbc6);overflow-wrap:anywhere}.slot-empty{min-height:102px}.slot-card>small{display:block;overflow-wrap:anywhere;margin-bottom:6px}.slot-card>button{margin-top:8px}.permission-list{list-style:none;padding:0}.permission-list li{padding:10px 0;border-top:1px solid var(--divider-color)}.permission-list li p{margin:4px 0}.header-actions{flex-wrap:wrap}</style><article><header class="workspace-header"><div><small>Material & Aufträge</small><h1>${e(titles)}</h1></div><div class="header-actions">${top}${this.canManageAms()?'<button type="button" class="roll-action" style="width:auto;padding:0 10px" data-action="ams-management"><ha-icon icon="mdi:tray-full" aria-hidden="true"></ha-icon> AMS verwalten</button>':''}${d?.can_manage_roll_permissions===true&&this.online!==false?'<button type="button" class="roll-action" style="width:auto;padding:0 10px" data-action="roll-permissions"><ha-icon icon="mdi:shield-account-outline" aria-hidden="true"></ha-icon> Berechtigungen</button>':''}${this.button('Aktualisieren','refresh')}<details class="tools"><summary title="Werkzeuge" aria-label="Werkzeuge"><ha-icon icon="mdi:dots-vertical" aria-hidden="true"></ha-icon></summary><div>${this.viewLink('history','Bestandsverlauf','history')}${this.viewLink('sync','Synchronisierung','sync')}${this.view!=='rolls'?this.viewLink('rolls','Rollen','package-variant'):''}</div></details></div></header><div class="status" role="status">${e(this.message)}</div>${!['slots','sync','costs','consumption'].includes(this.view)?this.toolbar():''}${content}${paging}</article>`;
    if(this.view==='consumption'){
      this.bindConsumptionFilters();
      this.bindConsumptionPanel(this.shadowRoot.querySelector('[data-consumption-panel]'));
    }
    const search=this.shadowRoot.querySelector('.search');if(search){search.oninput=ev=>{this.query=ev.target.value;s.page=1;this.resetListPosition(s);this.render();};if(selection){search.focus({preventScroll:true});search.setSelectionRange(...selection);}}
    this.shadowRoot.querySelectorAll('[data-filter]').forEach(input=>{const change=()=>{s.filters[input.dataset.filter]=input.value;s.page=1;this.resetListPosition(s);this.render();};input.onchange=change;if(['min','max','from','to'].includes(input.dataset.filter))input.oninput=change;});
    if(focusFilter){const input=this.shadowRoot.querySelector(`[data-filter="${focusFilter}"]`);input?.focus({preventScroll:true});if(filterSelection&&filterSelection[0]!=null)try{input.setSelectionRange(...filterSelection);}catch(_){}}
    this.shadowRoot.querySelectorAll('[data-sort-key]').forEach(b=>b.onclick=()=>{s.direction=s.sort===b.dataset.sortKey&&s.direction==='asc'?'desc':'asc';s.sort=b.dataset.sortKey;s.page=1;this.resetListPosition(s);this.render();});
    const sort=this.shadowRoot.querySelector('[data-sort]');if(sort)sort.onchange=()=>{s.sort=sort.value;s.page=1;this.resetListPosition(s);this.render();};const direction=this.shadowRoot.querySelector('[data-direction]');if(direction)direction.onchange=()=>{s.direction=direction.value;s.page=1;this.resetListPosition(s);this.render();};const size=this.shadowRoot.querySelector('[data-size]');if(size)size.onchange=()=>{s.size=Number(size.value);s.page=1;this.render();};
    this.shadowRoot.querySelectorAll('[data-roll]').forEach(row=>{row.ontoggle=()=>{this.expandedRolls??=new Set();if(row.open)this.expandedRolls.add(row.dataset.roll);else this.expandedRolls.delete(row.dataset.roll);};});
    this.shadowRoot.querySelectorAll('[data-nozzle-profiles]').forEach(row=>{row.ontoggle=()=>{
      this.expandedNozzleProfiles??=new Set();
      if(row.open)this.expandedNozzleProfiles.add(row.dataset.nozzleProfiles);
      else this.expandedNozzleProfiles.delete(row.dataset.nozzleProfiles);
    };});
    if(continuous)this.bindContinuousList(s,listTotal,position);
    this.bindActions();window.QuackNfc?.controller?.attach(this);void window.QuackNfc?.controller?.deliver();if(typeof queueMicrotask==='function')queueMicrotask(()=>this.processQrIntent());
    for(const [selector,key] of [['.filters','filtersOpen'],['.tools','toolsOpen'],['.scan-tools','scanOpen']]){const panel=this.shadowRoot.querySelector(selector);if(panel){panel.open=!!s[key];panel.ontoggle=()=>{s[key]=panel.open;this.rememberWorkspace();};}}
  }

  editor(title, fields, submit, options={}) {
    this.colorPicker?.close();
    this.editing=true; const e=escapeHtml;
    this.shadowRoot.querySelector('.editor')?.remove();
    const overlay=document.createElement('div'); overlay.className='editor';
    overlay.setAttribute('role','dialog');overlay.setAttribute('aria-modal','true');overlay.setAttribute('aria-label',title);
    overlay.innerHTML=`<form class="sheet"><h2>${e(title)}</h2>${fields}<p class="form-error" role="alert"></p><button type="submit" class="roll-action" title="${e(options.submitLabel||'Speichern')}" aria-label="${e(options.submitLabel||'Speichern')}"><ha-icon icon="mdi:content-save-outline" aria-hidden="true"></ha-icon>${options.showSubmitText?' Speichern':''}</button><button type="button" class="cancel roll-action" title="Abbrechen" aria-label="Abbrechen"><ha-icon icon="mdi:close" aria-hidden="true"></ha-icon></button></form>`;
    this.shadowRoot.append(overlay);
    const close=()=>{this.colorPicker?.close();this.editing=false;overlay.remove();this.render();};
    overlay.querySelector('.cancel').onclick=close;
    overlay.querySelector('form').onsubmit=async ev=>{ev.preventDefault(); const button=ev.target.querySelector('[type=submit]'); button.disabled=true;
      try { const result=await submit(new FormData(ev.target)); close();if(options.onSaved)options.onSaved(result); }
      catch(err) { overlay.querySelector('.form-error').textContent=this.error(err); button.disabled=false; }
    };
    return overlay;
  }
  async openColorPicker(overlay) {
    if(!window.QuackColorPicker)await import('/quack-materials/color_picker.js?v=20261007.5');
    const input=overlay.querySelector('[name=color]');
    this.colorPicker?.close();
    this.colorPicker=window.QuackColorPicker.open({parent:this.shadowRoot,initialColor:input.value,
      onApply:hex=>{input.value=hex;input.dispatchEvent(new Event('input',{bubbles:true}));},
      onClosed:()=>{this.colorPicker=null;}});
  }
  async processRestartIntent() {
    const ident=new URL(location.href).searchParams.get('restart_review');
    if(!ident||this.restartIntentSeen===ident||!this.data?.restart_reviews?.some(r=>r.job_uuid===ident))return;
    this.restartIntentSeen=ident;await this.handle('restart-review',ident);
  }
  async processOrderIntent() {
    if(this.view!=='orders')return;
    const ident=new URL(location.href).searchParams.get('open_order');
    if(!ident||this.orderIntentSeen===ident||!this.data?.orders?.some(order=>order.id===ident))return;
    this.orderIntentSeen=ident;
    await this.handle('cost-order',ident);
  }
  field(name,label,value='',type='text',required=false) { return `<label>${escapeHtml(label)}<input name="${escapeHtml(name)}" type="${type}" value="${escapeHtml(value)}" ${required?'required':''} ${type==='number'?'step="any"':''}></label>`; }
  options(items,selected) { return items.map(([id,name])=>`<option value="${escapeHtml(id)}" ${id===selected?'selected':''}>${escapeHtml(name)}</option>`).join(''); }
  assignRoll(id, selectedSlot='', scan=null) {
    const d=this.data, e=escapeHtml, roll=this.roll(id);
    if (!d.can_edit||this.online===false) throw Error('Bestand ist schreibgeschützt');
    if (!roll) throw Error('Unbekannte Rollen-UUID; Rolle vor der Zuordnung registrieren');
    if (roll.status==='archived') throw Error('Archivierte Rolle; vor der Zuordnung wiederherstellen');
    if (roll.remaining_mg===0) throw Error('Rolle ist leer; andere Rolle auswählen oder Bestand korrigieren');
    if (d.printer_assignment?.enabled) {
      if (!window.QuackSlots) throw Error('Rollenauswahl wird geladen; bitte gleich erneut versuchen');
      if (window.QuackSlots.isOpen()) return;
      this.editing=true;
      window.QuackSlots.open(this._hass,{slot:selectedSlot,spoolUuid:id,nfcRequest:scan?.id,nfcNotice:scan?.duplicate_notice===true,onSaved:()=>this.refresh(),onClosed:()=>{this.editing=false;this.refresh();}});
      return;
    }
    // Keep the reviewed occupants and revisions stable until Save or Cancel.
    // Refresh can update this.data during editing without rewriting the draft.
    const slots=d.slots.map(slot=>({...slot}));
    const occupants=new Map(d.spools.map(spool=>[spool.uuid,{...spool}]));
    const existing=slots.find(slot=>slot.spool_uuid===id);
    const initial=slots.some(slot=>slot.id===selectedSlot)?selectedSlot:(existing?.id||'');
    const describe=uuid=>uuid?`${rollDisplayName(occupants.get(uuid))||'Unbekannte Rolle'} · ${uuid}`:'Nicht zugeordnet';
    const fields=`<p><b>${e(rollDisplayName(roll))}</b></p><small>UUID: ${e(id)}</small><p>Materialprofil: ${e(materialProfileLabel(roll))}</p><p>Restbestand: ${this.grams(roll.remaining_mg)} g · ${this.grams(roll.available_mg)} g verfügbar · ${this.grams(roll.reserved_mg)} g reserviert</p><label>Slot<select name="slot" required><option value="" ${!initial?'selected':''}>Slot auswählen</option>${this.options(slots.map(slot=>[slot.id,`${slot.id} · ${describe(slot.spool_uuid)}`]),initial)}</select></label><p data-assignment-preview role="status"></p><p class="note">Speichern bestätigt die logische Zuordnung in HA. Laden am Drucker erfolgt separat. Eine bestehende Zuordnung zu einem anderen Slot muss zuerst bewusst aufgehoben werden.</p>`;
    this.editor('Rolle zuordnen',fields,f=>{
      const slot=slots.find(slot=>slot.id===f.get('slot'));
      if (!slot) throw Error('Vor dem Speichern einen Slot auswählen');
      if (slot.spool_uuid===id) throw Error('Diese Rolle ist dem gewählten Slot bereits zugeordnet');
      return this.action('assign',{slot:slot.id,spool_uuid:id,revision:slot.revision});
    });
    const overlay=this.shadowRoot.querySelector('.editor');
    overlay.setAttribute('role','dialog');overlay.setAttribute('aria-modal','true');overlay.setAttribute('aria-label','Rolle zuordnen');
    const select=overlay.querySelector('[name=slot]'), preview=overlay.querySelector('[data-assignment-preview]');
    const save=overlay.querySelector('form').querySelector('[type=submit]');
    const update=()=>{
      const slot=slots.find(slot=>slot.id===select.value);
      preview.textContent=slot?`${slot.id}: ${describe(slot.spool_uuid)} → ${describe(id)}`:'Slot auswählen, um die Zuordnung zu prüfen';
      save.disabled=!slot||slot.spool_uuid===id;
    };
    select.value=initial;select.onchange=update;update();select.focus();
  }
  async handle(action,id) {
    const d=this.data||{}, e=escapeHtml, requestKey=newRequestId(), key=()=>requestKey, revision=d.revision;
    try {
      if(action==='edit-order-status'){this.editOrderStatus(id);return;}
      if(action==='ams-management'){await this.showAmsManagement();return;}
      if(action==='roll-permissions'){await this.showRollPermissions();return;}
      if(action==='rainbow-edit'||action==='rainbow-remove'){this.showRainbowEditor(id,action==='rainbow-remove');return;}
      if(action==='preheat'||action==='preheat-refresh'){await this.showPreheat(id);return;}
      if(['preheat-cancel','preheat-retry','preheat-skip','preheat-extend'].includes(action)){await this.editPreheat(id,action.slice(8));return;}
      if(action==='restart-review') {
        if(!d.can_edit||this.online===false)throw Error('Bestand ist schreibgeschützt');
        const fresh=await this.api('inventory'),review=fresh.restart_reviews?.find(r=>r.job_uuid===id);
        if(!review)throw Error('Diese Neustartprüfung ist bereits erledigt.');
        const observed=review.observed||{},baseline=review.baseline||{};
        const sameIdentity=observed.name===review.name&&!(baseline.printer_job_id&&observed.progress?.printer_job_id&&baseline.printer_job_id!==observed.progress.printer_job_id);
        const choices=[['','Entscheidung auswählen'],['resume_same','Laufender Druck ist derselbe – weiterverfolgen'],['completed','Gemeldeten Abschluss dieses Drucks bestätigen'],['failed','Gemeldeten Abbruch dieses Drucks bestätigen'],['different_job','Aktuellen Druck separat erfassen – ursprünglichen offen lassen'],['original_completed','Ursprünglicher Druck ist abgeschlossen – bestätigen'],['original_failed','Ursprünglicher Druck ist abgebrochen – gespeicherte Schätzung verwenden'],['keep_pending','Prüfung weiterhin offen lassen']].filter(([action])=>!['resume_same','completed','failed'].includes(action)||sameIdentity&&
          (action==='resume_same'?['prepare','running','pause'].includes(observed.state):observed.state===(action==='completed'?'finish':'failed')));
        const fields=`<p><b>Ursprünglicher Druck: ${e(review.name)}</b></p><p>Aktuelle Meldung: ${e(observed.name||'Noch keine frischen Daten')} · ${e(this.label(observed.state))}</p><p>Zuletzt gespeichert: ${baseline.progress_percent==null?'Fortschritt unbekannt':e(baseline.progress_percent)+' %'}</p><label>Entscheidung<select name="decision" required>${this.options(choices,'')}</select></label><p>Die Bestätigung betrifft den ursprünglichen Druck und seine Rollen. Bei Abbruch wird nur dessen gespeicherter Fortschritt verwendet. Fehlende Mengen bleiben zur Verbrauchsprüfung offen. Ein anderer laufender Druck wird nicht gestoppt oder verändert.</p><label><input type="checkbox" name="confirmed" required> Ich habe den ursprünglichen Druck und das gewählte Ergebnis geprüft.</label>`;
        // Heartbeats advance the global ledger while this dialog is open.
        // Refresh on submit, but never carry a decision across changed identity.
        const decisionState=snapshot=>{
          const r=snapshot.restart_reviews?.find(r=>r.job_uuid===id),o=r?.observed||{},p=o.progress||{};
          const job=snapshot.jobs?.find(j=>j.uuid===id);
          return JSON.stringify([r?.name,r?.reason,r?.pending,r?.requires_confirmation,r?.blocks_observation,r?.session_boot_at,r?.baseline,
            o.fresh,o.name,o.state,p.printer_job_id,p.total_layers,
            job&&[job.name,job.state,job.allocations,job.settlement]]);
        };
        const reviewedState=decisionState(fresh);let pendingRequest;
        this.editor('Druck nach HA-Neustart prüfen',fields,form=>{
          if(!form.has('confirmed')||!choices.some(([value])=>value&&value===form.get('decision')))throw Error('Entscheidung auswählen und Prüfung bestätigen.');
          return (async()=>{
            const action=form.get('decision');
            if(pendingRequest&&pendingRequest.action!==action)throw Error('Die vorherige Bestätigung ist noch unklar. Zuerst dieselbe Entscheidung erneut prüfen.');
            for(let attempt=0;attempt<3;attempt++){
              if(!pendingRequest){
                const latest=await this.api('inventory');
                if(!latest.can_edit)throw Error('Bestand ist schreibgeschützt');
                if(decisionState(latest)!==reviewedState)throw Error('Druckstatus hat sich geändert. Dialog schließen und erneut prüfen.');
                pendingRequest={job_uuid:id,action,confirmed:true,revision:latest.revision,request_key:key()};
              }
              try{return await this.action('restart_confirmation',pendingRequest);}
              catch(err){
                // Only an explicit pre-commit revision rejection is safe to retry
                // with a new payload. Unknown outcomes retain the receipt key.
                if(this.error(err)!=='HA changed; reload before restart confirmation')throw err;
                pendingRequest=null;
              }
            }
            throw Error('HA wird gerade aktualisiert. Bitte die Bestätigung erneut speichern.');
          })();
        },{submitLabel:'Prüfung bestätigen'});return;
      }
      if(action==='mark-paid') {
        if(this.busy)return;
        if(!d.can_edit||this.online===false)throw Error('Bestand ist schreibgeschützt');
        const result=this.costStatementView;
        if(!result||result.order.id!==id)throw Error('Kostenaufstellung zuerst öffnen.');
        if(result.order.archived||result.payment)throw Error('Dieser Auftrag ist bereits bezahlt oder archiviert.');
        await this.action('order_paid',{order_uuid:id,revision:result.revision,request_key:this.paymentRequestKey||key()});
        await this.showAccounting('order',id);return;
      }
      if(action==='cost-statement') {const result=await this.api('accounting?order_uuid='+encodeURIComponent(id));this.showCostStatement(result);return;}
      if(['new-extra-cost','edit-extra-cost','remove-extra-cost'].includes(action)) {
        if(!d.can_edit||this.online===false)throw Error('Bestand ist schreibgeschützt');
        const [orderId,itemId]=id.split(':');
        const result=await this.api('accounting?order_uuid='+encodeURIComponent(orderId));
        if(result.order?.archived)throw Error('Den Auftrag vor einer Kostenänderung wiederherstellen.');
        const items=result.extra_costs?.items||[];
        const item=items.find(row=>row.id===itemId);
        if(action!=='new-extra-cost'&&!item)throw Error('Unbekannte Sonderkostenposition; Auftrag neu öffnen.');
        const costId=item?.id||newRequestId();
        const clean=row=>({id:row.id,description:row.description,quantity_milli:row.quantity_milli,unit_price_micros:row.unit_price_micros});
        let fields=`<p>${e(result.order.title)}</p>`;
        if(action==='remove-extra-cost')fields+=`<p>Sonderkostenposition <b>${e(item.description)}</b> entfernen?</p><p>Gespeicherte Rechnungen und der Änderungsverlauf bleiben erhalten.</p>`;
        else fields+=this.field('description','Bezeichnung',item?.description||'','text',true)+
          this.field('quantity','Anzahl',item?item.quantity_milli/1000:1,'text',true)+
          this.field('unit_value','Einzelwert ('+result.order.currency+')',item?item.unit_price_micros/1e6:'','text',true)+
          '<p>Anzahl × Einzelwert ergibt den Gesamtbetrag. Bis zu drei Nachkommastellen für die Anzahl; jede Position wird auf Cent gerundet.</p>';
        this.editor(action==='remove-extra-cost'?'Sonderkostenposition entfernen':action==='edit-extra-cost'?'Sonderkostenposition bearbeiten':'Sonderkostenposition hinzufügen',fields,form=>{
          let updated=items.map(clean);
          if(action==='remove-extra-cost')updated=updated.filter(row=>row.id!==costId);
          else {
            const description=String(form.get('description')||'').trim();
            if(!description||description.length>256)throw Error('Bezeichnung mit höchstens 256 Zeichen eingeben');
            const quantity=costDecimal(form.get('quantity'),3,1e9);
            if(!quantity)throw Error('Anzahl muss größer als 0 sein');
            const changed={id:costId,description,quantity_milli:quantity,unit_price_micros:costDecimal(form.get('unit_value'),6,1e12)};
            updated=item?updated.map(row=>row.id===costId?changed:row):[...updated,changed];
          }
          return this.action('order_cost_items',{order_uuid:orderId,items:updated,revision:result.revision,request_key:key()});
        },{submitLabel:action==='remove-extra-cost'?'Position entfernen':'Speichern',onSaved:()=>this.showAccounting('order',orderId).catch(error=>{this.message=this.error(error);this.render();})});return;
      }
      if(['prev-page','next-page','reset-filters','refresh'].includes(action)) {
        const state=this.workspaceState();
        if(action==='reset-filters'){state.filters={archive:'active'};this.query='';state.query='';state.page=1;this.resetListPosition(state);}
        else if(action==='prev-page')state.page=Math.max(1,state.page-1);
        else if(action==='next-page')state.page+=1;
        else {await this.refresh();return;}
        this.render();return;
      }
      if(action==='profile-group'){this.familyGroup(this.roll(id));return;}
      if(action==='profile-family'){this.familyEditor(this.roll(id));return;}
      if(['profile-variant-add','profile-variant-edit','profile-variant-delete'].includes(action)){this.profileVariantEditor(action,id);return;}
      if(action==='roll-details'){this.rollDetails(id);return;}
      if(action==='edit-filament-properties'){await this.editFilamentProperties(id);return;}
      if(action==='filament-property-catalog'){await this.editFilamentCatalog();return;}
      if(action==='customer-details'){this.customerDetails(id);return;}
      if(action==='customer-new-order'){this.quickOrderEditor(id);return;}
      if(action==='order-reminder-settings'){this.globalOrderReminderEditor();return;}
      if(action==='edit-order-intake'){
        const result=await this.api('accounting?order_uuid='+encodeURIComponent(id));
        if(result.order.archived)throw Error('Vor dem Bearbeiten wiederherstellen');
        this.quickOrderEditor('',result.order,result.intake);
        return;
      }
      if(action==='slot-pick'){
        if(!d.can_edit||this.online===false)throw Error('Bestand ist schreibgeschützt');
        if(d.printer_assignment?.enabled){if(!window.QuackSlots)throw Error('Rollenauswahl wird geladen');this.editing=true;window.QuackSlots.open(this._hass,{slot:id,onSaved:()=>this.refresh(),onClosed:()=>{this.editing=false;void this.refresh();}});}
        else {const choices=d.spools.filter(r=>r.status!=='archived'&&r.remaining_mg>0);this.editor('Rolle für '+id+' auswählen',`<label>Rolle<select name="spool_uuid" required><option value="">Rolle auswählen</option>${this.options(choices.map(r=>[r.uuid,rollDisplayName(r)]),'')}</select></label>`,form=>form.get('spool_uuid'),{onSaved:uuid=>this.assignRoll(uuid,id)});}
        return;
      }
      if(action==='assign-order') {
        if(!d.can_edit) throw Error('Bestand ist schreibgeschützt');
        const job=d.jobs.find(row=>row.uuid===id);
        if(!job) throw Error('Unbekannter Druck');
        const current=job.customer_order_uuid||null;
        const oldOrder=d.orders.find(order=>order.id===current);
        if(oldOrder?.archived) throw Error('Den aktuellen Auftrag wiederherstellen, bevor die Druckzuordnung geändert wird.');
        const choices=d.orders.filter(order=>order.id===current||(!order.archived&&['active','draft'].includes(order.status)));
        const describe=order=>`${d.customers.find(customer=>customer.id===order.customer_id)?.name||'Unbekannter Kunde'} · ${order.order_number?order.order_number+' · ':''}${order.title}`;
        const fields=`<p><b>${e(job.name)}</b> · ${e(this.label(job.state))}</p><label>Kundenauftrag<select name="customer_order_uuid">${this.options([['','Ohne Auftrag / privater Druck'],...choices.map(order=>[order.id,describe(order)])],current||'')}</select></label><p>Die erfassten Druckkosten werden dem gewählten Auftrag zugeordnet. Materialverbrauch, Bestand, gespeicherte Preise und Laufzeit bleiben erhalten.</p><p class="note">Abgeschlossene oder stornierte Zielaufträge müssen wieder geöffnet, archivierte Aufträge wiederhergestellt werden. Gespeicherte Rechnungen behalten ihre ursprünglichen Werte.</p>`;
        this.editor('Druck einem Auftrag zuordnen',fields,form=>{
          const selected=form.get('customer_order_uuid')||null;
          if(selected&&!choices.some(order=>order.id===selected))throw Error('Verfügbaren Kundenauftrag auswählen');
          return this.action('job_order',{job_uuid:id,expected_order_uuid:current,customer_order_uuid:selected,revision,request_key:key()});
        });return;
      }
      if(['cost-job','cost-order','cost-customer'].includes(action)) {await this.showAccounting(action.slice(5),id);return;}
      if(action==='open-invoice') {
        const result=await this.api('accounting?invoice_uuid='+encodeURIComponent(id));
        this.showSavedInvoice(result);return;
      }
      if(action==='create-invoice') {
        // Compatibility for an already-open older frontend action.
        const result=await this.api('accounting?order_uuid='+encodeURIComponent(id));
        this.showCostStatement(result);return;
      }
      if (action==='export-recovery') {
        if (this.busy) return;
        this.busy=true;
        try {
          const bundle=await this.api('recovery');
          const objectUrl=URL.createObjectURL(new Blob([JSON.stringify(bundle)],{type:'application/json'}));
          const link=document.createElement('a');link.href=objectUrl;
          link.download='quack-ha-recovery-'+new Date().toISOString().slice(0,10)+'.json';
          link.click();setTimeout(()=>URL.revokeObjectURL(objectUrl),1000);
          this.message='Wiederherstellungsdaten heruntergeladen';
        } finally {this.busy=false;this.render();}
        return;
      }
      if (action==='correct-consumption') {
        const job=d.jobs.find(j=>j.uuid===id);
        if (!job?.settlement || job.source!=='quack_provider') throw Error('Dieser Druck hat noch keinen gebuchten Verbrauch');
        const quantities=job.settlement.consumption||{};
        const rolls=Object.keys(quantities);
        let fields=`<p>${e(job.name)}</p><p>Neuen Gesamtverbrauch je Rolle eingeben. Es wird nur die Differenz zum bisherigen Verbrauch gebucht; Verlauf und ausgestellte Rechnungen bleiben erhalten.</p>`;
        for (const uuid of rolls) fields+=this.field('grams_'+uuid,(rollDisplayName(this.roll(uuid))||uuid)+' verbraucht (g)',this.grams(quantities[uuid]),'text',true);
        fields+='<label>Verbrauchsqualität<select name="quality"><option value="estimated">Geschätzt</option><option value="measured">Gewogen</option></select></label>';
        this.editor('Druckverbrauch korrigieren',fields,f=>this.action('correct_consumption',{
          job_uuid:id,revision,request_key:key(),confirmed:true,quality:f.get('quality'),
          consumption:Object.fromEntries(rolls.map(uuid=>[uuid,gramsToMg(f.get('grams_'+uuid))]))
        }));return;
      }
      if (action==='discard-provider') {
        if(!d.can_edit||this.online===false)throw Error('Bestand ist schreibgeschützt');
        const fresh=await this.api('inventory'),job=fresh.jobs?.find(j=>j.uuid===id);
        if(!fresh.can_edit||!job?.can_discard_provider)throw Error('Dieser Übertragungsversuch kann nicht mehr als nicht gestartet bestätigt werden.');
        const fields=`<p><b>${e(job.name)}</b></p><p>Nur bestätigen, wenn die Übertragung abgebrochen wurde und dieser Druck auf dem Drucker nicht gestartet ist. Der Versuch wird als verworfen mit 0 g Verbrauch abgeschlossen; seine Reservierung wird freigegeben. Bestand, Auftrag und andere Drucke bleiben erhalten.</p><label><input type="checkbox" name="confirmed" required> Ich bestätige: Dieser Druck ist nicht gestartet und hat kein Filament verbraucht.</label>`;
        this.editor('Abgebrochene Übertragung prüfen',fields,f=>{
          if(f.get('confirmed')!=='on')throw Error('Bitte den nicht gestarteten Druck ausdrücklich bestätigen.');
          return this.action('discard_provider',{job_uuid:id,revision:fresh.revision,request_key:key(),confirmed:true});
        },{submitLabel:'Als nicht gestartet bestätigen'});return;
      }
      if (action==='edit-print-status') {
        if(!d.can_edit||this.online===false)throw Error('Bestand ist schreibgeschützt');
        const job=d.jobs.find(j=>j.uuid===id);
        if(!job)throw Error('Unbekannter Druck');
        const states=['reserved','printing','paused','needs_review','completed','failed','discarded'];
        const fields=`<p><b>${e(job.name)}</b></p><label>Status<select name="outcome">${this.options(states.map(state=>[state,this.label(state)]),job.state)}</select></label><p>Diese Korrektur ändert nur den erfassten Status. Sie sendet keinen Druckerbefehl. Verbrauch, Bestände und bestehende Reservierungen bleiben erhalten; unbekannter Verbrauch bleibt offen und wird nicht als 0 g gebucht.</p>`;
        this.editor('Druckstatus ändern',fields,form=>this.action('edit_print_status',{
          job_uuid:id,revision,request_key:key(),confirmed:true,outcome:form.get('outcome')
        }));return;
      }
      if (action==='reconcile-provider' || action==='set-print-status') {
        const manual=action==='set-print-status';
        if (manual && (!d.can_edit || this.online===false)) throw Error('Bestand ist schreibgeschützt');
        const job=d.jobs.find(j=>j.uuid===id);
        if (manual ? (!job || job.source!=='quack_provider' || job.settlement) : !job?.can_reconcile_provider) throw Error('Dieser Druck kann nicht abgeschlossen werden');
        const rolls=[...new Set(job.allocations.map(a=>a.spool_uuid))];
        let fields=`<p>${e(job.name)} · Printer: ${e(job.observed_outcome)}</p><p>Gesamtverbrauch je reservierter Rolle eingeben. 0 nur verwenden, wenn kein Material verbraucht wurde. Ursprüngliche Material- und Preisdaten bleiben beim Druck.</p>`;
        for (const uuid of rolls) fields+=this.field('grams_'+uuid,(rollDisplayName(this.roll(uuid))||uuid)+' verbraucht (g)','','text',true);
        fields+='<label>Ergebnis<select name="outcome"><option value="failed">Fehlgeschlagen</option><option value="completed">Abgeschlossen</option></select></label><label>Verbrauchsqualität<select name="quality"><option value="estimated">Geschätzt</option><option value="measured">Gewogen</option></select></label>';
        if (manual) fields='<p>Nur verwenden, wenn dieser Druckversuch am Drucker beendet ist. Verbrauch je Rolle ausdrücklich eintragen; 0 nur, wenn nichts verbraucht wurde.</p>'+fields;
        this.editor(manual?'Druckstatus ändern':'Druckverbrauch prüfen',fields,f=>this.action(manual?'set_print_status':'reconcile_provider',{
          job_uuid:id,revision,request_key:key(),confirmed:true,outcome:f.get('outcome'),quality:f.get('quality'),
          consumption:Object.fromEntries(rolls.map(uuid=>[uuid,gramsToMg(f.get('grams_'+uuid))]))
        }));return;
      }
      if (action==='label') {
        const box=document.createElement('div'); box.className='editor';
        const show=async target=>{
          const label=await this.api('action/label',{spool_uuid:id,target});
          const app=target==='app';
          box.innerHTML=`<div class="sheet"><h2>${e(rollDisplayName(this.roll(id)))}</h2><p>${app?'HA-App':'Browser'} QR</p><img alt="Roll QR code" src="data:image/svg+xml;charset=utf-8,${encodeURIComponent(label.svg)}"><p><code>${e(id)}</code></p><p>${e(label.payload)}</p><p>${app?'Mit der iPhone-Kamera scannen, um die konfigurierte HA-App zu öffnen.':'Scannen öffnet den Browser. Die HTTPS-Einstellungen müssen zur HA-Adresse passen.'} Danach einen Slot auswählen. Archivierte und leere Rollen können nicht zugeordnet werden.</p><p data-error role="alert"></p><a download="roll-${e(id)}-${target}.svg" href="data:image/svg+xml;charset=utf-8,${encodeURIComponent(label.svg)}">Druckbares SVG herunterladen</a><button data-switch>${app?'Browser-QR':'HA-App-QR'}</button><button data-close class="roll-action" title="Schließen" aria-label="Schließen"><ha-icon icon="mdi:close" aria-hidden="true"></ha-icon></button></div>`;
          box.querySelector('[data-close]').onclick=()=>{this.editing=false;box.remove();this.render();};this.bindActions(box);
          const switchButton=box.querySelector('[data-switch]');
          switchButton.onclick=async()=>{
            switchButton.disabled=true;
            try { await show(app?'web':'app'); }
            catch(err) { switchButton.disabled=false;box.querySelector('[data-error]').textContent=this.error(err); }
          };
        };
        await show('app');this.editing=true;this.shadowRoot.append(box);return;
      }
      if (action==='nfc-write') {
        if (!d.can_edit||this.online===false) throw Error('Bestand ist schreibgeschützt');
        if (!this.roll(id)) throw Error('Unknown roll UUID');
        if (!window.QuackNfc) throw Error('NFC support is still loading. Reopen the Companion app.');
        this.editing=false;this.shadowRoot.querySelector('.editor')?.remove();this.busy=true;
        this.message='NFC-Schreiben in der Companion-App …';this.render();
        try {
          const result=await window.QuackNfc.writeTag(this._hass,this.roll(id));
          if(result.written){await this.markLabel(id,'nfc',true,'native_write');this.message='NFC-Tag beschrieben.';}
          else this.message=result.outcome==='unsuccessful'?'NFC-Schreiben abgebrochen oder fehlgeschlagen.':'NFC-Schreibdialog angefordert; Ergebnis noch nicht bestätigt. In den Rollendetails bestätigen.';
        }finally{this.busy=false;if(!this.editing)this.render();}
        if(typeof setTimeout==='function')setTimeout(()=>{if(this.message.startsWith('NFC-')){this.message='';if(!this.editing)this.render();}},8000);
        return;
      }
      if (action==='label-nfc-confirm'||action==='label-reset') {
        if(!d.can_edit||this.online===false)throw Error('Bestand ist schreibgeschützt');
        const reset=action==='label-reset';
        const title=reset?'NFC-Bestätigung zurücksetzen':'NFC-Schreiben bestätigen';
        this.editor(title,`<p>${e(rollDisplayName(this.roll(id)))}</p><p>${reset?'Den NFC-Haken entfernen.':'Nur bestätigen, wenn der Tag tatsächlich beschrieben wurde.'}</p>`,async()=>{
          await this.markLabel(id,'nfc',!reset);
        });return;
      }
      if (action==='nfc-settings') {
        const result=await window.QuackNfc.request('devices');
        const selected=result.default_device||'';
        this.editor('NFC-Standardgerät',`<label>Standard für mein Konto<select name="device_id">${this.options([['','Undefiniert – mögliche Mehrfachanzeige'],...result.devices.map(device=>[device.id,device.name])],selected)}</select></label><p>Bei „Undefiniert“ ist keine Geräteverknüpfung erforderlich. Dialoge können auf mehreren geöffneten Geräten deines Kontos erscheinen.</p>`,form=>window.QuackNfc.request('preferences',{device_id:form.get('device_id')||null,confirmed:true}));return;
      }
      if (action==='nfc-link') {
        if (!d.can_edit||this.online===false) throw Error('Bestand ist schreibgeschützt');
        if (!window.QuackNfc?.request) throw Error('Diese Seite in der Companion-App öffnen.');
        const result=await window.QuackNfc.request('devices');
        if (!result.devices.length) throw Error(this.nfcText('No Companion device registered for this HA user.','Für diesen HA-Benutzer ist kein Companion-Gerät registriert.'));
        const fields=`<p>${e(this.nfcText('Choose the phone you are using now. This replaces any previous link for that device.','Wähle das Handy, das du gerade verwendest. Eine frühere Verknüpfung dieses Geräts wird ersetzt.'))}</p><label>${e(this.nfcText('This phone','Dieses Handy'))}<select name="device_id" required><option value="">${e(this.nfcText('Select this phone','Dieses Handy auswählen'))}</option>${this.options(result.devices.map(device=>[device.id,device.name]),null)}</select></label>`;
        this.editor(this.nfcText('Link this phone','Dieses Handy verknüpfen'),fields,async form=>{
          const device=form.get('device_id');
          if (!device || !result.devices.some(item=>item.id===device)) throw Error('Vor dem Speichern dieses Handy auswählen');
          await window.QuackNfc.request('bind',{device_id:device,confirmed:true});
          this.message=this.nfcText('Phone linked. Scan a roll tag to select a slot.','Handy verknüpft. Scanne einen Spulen-Tag, um einen Slot auszuwählen.');
        });return;
      }
      if (action==='nfc-unlink') {
        if (!d.can_edit||this.online===false) throw Error('Bestand ist schreibgeschützt');
        if (!window.QuackNfc?.request) throw Error('Diese Seite in der Companion-App öffnen.');
        this.editor(this.nfcText('Unlink this phone','Verknüpfung aufheben'),'<p>'+e(this.nfcText('Stop opening scanned rolls in this app session.','Gescannte Spulen werden in dieser App-Sitzung nicht mehr automatisch geöffnet.'))+'</p>',async()=>{
          await window.QuackNfc.request('unbind');
          this.message=this.nfcText('Phone unlinked.','Verknüpfung aufgehoben.');
        });return;
      }
      if (action==='assign-roll'||action==='select-slot') { this.assignRoll(id);return; }
      if (action==='scan') { this.assignRoll(decodeSpool(this.shadowRoot.querySelector('#scan').value),this.shadowRoot.querySelector('#slot').value);return; }
      if (action==='clear') {
        await this.action('assign',{slot:id,spool_uuid:null,revision:d.slots.find(s=>s.id===id).revision});this.render();return;
      }
      if (['archive','restore'].includes(action)) {
        if (!this.canChangeRoll('archive')) throw Error('Bestand ist schreibgeschützt');
        const assigned=action==='archive' && d.slots.some(slot=>slot.spool_uuid===id);
        this.editor(action==='archive'?'Rolle archivieren':'Rolle wiederherstellen',`<p>${e(rollDisplayName(this.roll(id)))} · ${e(id)}</p>${assigned?'<p>Die Rolle wird dabei aus dem Druckerslot ausgebucht.</p>':''}`,()=>this.action(action,{spool_uuid:id,revision,request_key:key()}));return;
      }
      if (action==='weigh') {
        if (!this.canChangeRoll('weigh')) throw Error('Bestand ist schreibgeschützt');
        const roll=this.roll(id);
        const stockRevision=roll.stock_revision;
        let attempt;
        this.editor('Gewogenen Restbestand erfassen',this.field('grams','Restliches Filament (g), ohne Leerrollengewicht',roll.remaining_mg/1000,'text',true),f=>{
          const amount=gramsToMg(f.get('grams'));
          if (attempt?.amount!==amount) attempt={amount,key:attempt?newRequestId():key()};
          return this.action('weigh',{spool_uuid:id,remaining_mg:amount,revision,stock_revision:stockRevision,request_key:attempt.key});
        });return;
      }
      if (action==='new-roll'||action==='edit-roll') {
        if (action==='new-roll' ? !this.canCreateRoll() : !this.canChangeRoll('edit'))
          throw Error('Bestand ist schreibgeschützt');
        const editing=action==='edit-roll';
        const canSetRainbow=d.can_edit===true;
        const canSetNominal=!editing || this.canChangeRoll('weigh');
        if (editing ? !this.roll(id) : !!id) throw Error('Ungültige Rolle');
        const r=this.roll(id)||{material_type:'PLA',color:'#FFFFFF',nominal_mg:1000000,remaining_mg:1000000,diameter_mm:1.75,density_g_cm3:1.24,material_price_per_kg_micros:20000000};
        let fields=`<small>UUID: ${e(id||'Wird beim Speichern automatisch erstellt')}</small>`;
        for (const [n,l] of [['product','Produkt'],['manufacturer','Hersteller'],['material_type','Materialtyp'],['material_preset','Quack-Materialprofil (optional; leer verwendet Standard)']]) fields+=this.field(n,l,n==='product'?rollProductName(r):r[n]||'','text',n!=='material_preset');
        fields+='<p class="note">Produkt: Farbe, Serie oder Variante – zum Beispiel Ocean Blue, Matte oder Basic. Anzeige: Hersteller Material Produkt. Bei bisherigen Gesamtnamen wird nur der Zusatz vorgeschlagen; ohne Zusatz die ungefähre Farbfamilie. Speichern übernimmt deine Eingabe.</p>';
        fields+=`<datalist id="profiles">${(d.profile_catalog||[]).map(p=>`<option value="${e(p)}"></option>`).join('')}</datalist>`;
        if (canSetRainbow) fields+=this.rainbowFields(r.rainbow_preview,true);
        fields+=this.field('color',canSetRainbow?'sRGB-Standardfarbe':'sRGB-Farbe',r.color,'color')+'<button type="button" data-color-photo class="roll-action" title="Farbe aus Kamera / Foto übernehmen" aria-label="Farbe aus Kamera / Foto übernehmen"><ha-icon icon="mdi:camera-iris" aria-hidden="true"></ha-icon></button>';
        if (canSetNominal) fields+=this.field('nominal','Nennfüllmenge (g)',r.nominal_mg/1000);
        if (!id) fields+=this.field('remaining','Anfänglicher Restbestand (g)',r.remaining_mg/1000);
        fields+=this.field('diameter_mm','Durchmesser (mm)',r.diameter_mm,'number')+this.field('density_g_cm3','Dichte (g/cm³)',r.density_g_cm3,'number')+this.field('price','Materialpreis (EUR/kg)',(r.material_price_per_kg_micros||0)/1e6,'number');
        const rollFields=[
          ...['product','manufacturer','material_type','material_preset','color'].map(name=>[name,name,String]),
          ['diameter_mm','diameter_mm',Number], ['density_g_cm3','density_g_cm3',Number],
          ['price','material_price_per_kg_micros',value=>Math.round(Number(value)*1e6)],
        ];
        if (canSetNominal) rollFields.push(['nominal','nominal_mg',gramsToMg]);
        if (!id) rollFields.push(['remaining','remaining_mg',gramsToMg]);
        let readPreview, initialFields, attempt;
        const current=r.rainbow_preview;
        const initialPreview=current?{colors:current.colors,spacing:current.spacing,grams:current.grams}:null;
        this.editor(id?'Rolle bearbeiten':'Neue Rolle',fields,f=>{
          const preview=readPreview?.(f) ?? null;
          const previewChanged=canSetRainbow && JSON.stringify(preview)!==JSON.stringify(initialPreview);
          const data={};
          for (const [field,name,convert] of rollFields) {
            const value=f.get(field);
            if (!initialFields || value!==initialFields.get(field)) data[name]=convert(value);
          }
          let command=editing?'edit':'create';
          if (editing && !previewChanged)
            data.expected=Object.fromEntries(Object.keys(data).map(name=>[name,r[name]??null]));
          if (editing) data.spool_uuid=id;
          if (previewChanged) {
            if (editing && Object.keys(data).length===1) command='rainbow_preview';
            data.rainbow_preview=preview;
          }
          const fingerprint=JSON.stringify([command,data]);
          if (attempt?.fingerprint!==fingerprint) {
            attempt={fingerprint,key:attempt?newRequestId():key()};
          }
          if (this.busy) throw Error('Speichern derzeit nicht möglich');
          return this.action(command,{...data,revision,request_key:attempt.key});
        });this.shadowRoot.querySelector('[name=material_preset]').setAttribute('list','profiles');
        const overlay=this.shadowRoot.querySelector('.editor');
        if (canSetRainbow) {
          readPreview=this.mountRainbowFields(overlay,r);
        }
        if (editing) initialFields=new FormData(overlay.querySelector('form'));
        overlay.querySelector('[data-color-photo]').onclick=()=>this.openColorPicker(overlay).catch(error=>{overlay.querySelector('.form-error').textContent=this.error(error);});return;
      }
      if (/customer|order/.test(action)) {this.recordEditor(action,id);return;}
      if (action==='release-stockless') {
        if (!d.can_edit || this.online===false) throw Error('Bestand ist schreibgeschützt');
        const job=d.jobs.find(item=>item.uuid===id);
        if (!job?.stockless_attempt || job.state!=='reserved' || job.settlement) throw Error('Der Druck kann nicht freigegeben werden');
        const request_key=key();
        this.editor('Nicht gestarteten Druck freigeben',
          '<p>Nur bestätigen, wenn der Druck nicht gestartet wurde. Falls die Vorheizung läuft, brich sie zuerst ab.</p>',async()=>{
          const result=await this.api('v1/print-jobs/'+encodeURIComponent(id)+'/transitions/release_untracked',
            {request_key,data:{confirmed:true},response:'provider'});
          this.message='Druckversuch beendet';await this.refresh();return result;
        },{submitLabel:'Nicht gestartet bestätigen'});return;
      }
      if(action==='reconcile') {
        const currentJob=d.jobs?.find(item=>item.uuid===id);
        const fields=`<label>Rolle<select name="spool_uuid">${this.options(d.spools.filter(s=>s.status!=='archived').map(s=>[s.uuid,rollDisplayName(s)+' · '+this.grams(s.remaining_mg)+' g']),currentJob?.primary_spool_uuid||null)}</select></label><label>Slot<select name="slot">${this.options(d.slots.map(s=>[s.id,s.id]),'A1')}</select></label>`+this.field('grams','Verbrauch der ersten Rolle (g, gemessen oder bewusst geschätzt)', '', 'text',true)+`<label>Ergebnis<select name="outcome"><option value="completed">Abgeschlossen</option><option value="failed">Fehlgeschlagen</option></select></label><label>Verbrauchsqualität<select name="quality"><option value="estimated">Geschätzt</option><option value="measured">Gewogen</option></select></label><label>Auftrag<select name="customer_order_uuid"><option value="">Nicht zugeordnet</option>${this.options(d.orders.filter(o=>!o.archived).map(o=>[o.id,o.title]),null)}</select></label>`;
        const successor=
          `<label>Nachfolgerrolle (optional)<select name="successor_spool_uuid"><option value="">Keine zweite Rolle</option>${this.options(d.spools.filter(s=>s.status!=='archived').map(s=>[s.uuid,rollDisplayName(s)+' · '+this.grams(s.remaining_mg)+' g']),currentJob?.successor_spool_uuid||null)}</select></label>`
          +this.field('successor_grams','Verbrauch der Nachfolgerrolle (g)', '', 'text',false);
        const requestKey=key();
        this.editor('Beobachteten Druck prüfen',fields+successor+
          '<p class="note">Nur Mengen buchen, die noch nicht vom Bestand abgezogen wurden. Ohne zweite Rolle bleibt die Buchung einrollig.</p>',f=>{
          const data={job_uuid:id,spool_uuid:f.get('spool_uuid'),slot:f.get('slot'),consumed_mg:gramsToMg(f.get('grams')),outcome:f.get('outcome'),quality:f.get('quality'),customer_order_uuid:f.get('customer_order_uuid')||null,revision,request_key:requestKey};
          const replacement=f.get('successor_spool_uuid'), grams=String(f.get('successor_grams')||'').trim();
          if (replacement) {
            if (replacement===data.spool_uuid || !grams) throw new Error('Wähle eine andere Nachfolgerrolle und gib ihren Verbrauch an (auch 0 g ist möglich).');
            data.successor_spool_uuid=replacement;
            data.successor_consumed_mg=gramsToMg(grams);
            data.confirmed=true;
          } else if (grams) throw new Error('Wähle zur angegebenen Menge eine Nachfolgerrolle.');
          return this.action('reconcile_observed',data);
        },{submitLabel:'Verbrauch buchen'});
      }
    } catch(err) {
      this.message=this.error(err);
      const sheetError=this.shadowRoot?.querySelector('.sheet-error');
      if(this.editing&&sheetError)sheetError.textContent=this.message;
      else if(!this.editing)this.render();
    }
  }
}
customElements.define('quack-inventory-card',QuackInventoryCard);
window.customCards=window.customCards||[];
window.customCards.push({type:'quack-inventory-card',name:'Quack Inventory',description:'Central physical rolls, customers, orders and print attempts'});
