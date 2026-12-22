const number = new Intl.NumberFormat('de-DE', {maximumFractionDigits: 3});
const compact = new Intl.NumberFormat('de-DE', {maximumFractionDigits: 1});
const DAY = 864e5;
const defaultSwatch = '#8492a2';
const groupLabels = {filament:'Filament', roll:'Rolle', manual:'Eigene Gruppe', family:'Eigene Farbfamilie'};
const metricLabels = {total:'Gesamtverbrauch', print:'Anzahl Drucke', order:'Anzahl Kundenaufträge',
  mean:'Ø je Kundenauftrag', median:'Median je Kundenauftrag'};
const sortLabels = {metric:'Angezeigter Kennzahl', total:'Gesamtverbrauch', print:'Anzahl Drucke',
  order:'Anzahl Kundenaufträge', name:'Name A–Z', reverse:'Name Z–A'};

export const defaults = {group:'filament', metric:'total', sort:'metric', unit:'g', grain:'auto',
  timeline:'volume', sample:'order', composition:'g', groupKey:null, printList:false, mixOpen:false,
  mixPicker:false, orders:null};

const hex = value => /^#[0-9a-f]{6}$/i.test(value || '') ? value.toUpperCase() : '';

const total = rows => rows.reduce((acc,row)=>acc+row.mg,0);
const linked = rows => rows.filter(row=>row.order);
function groupRows(rows, key) {
  const groups=new Map();
  for(const row of rows){
    const value=key(row);
    if(!groups.has(value))groups.set(value,[]);
    groups.get(value).push(row);
  }
  return groups;
}
const totalsBy = (rows,key) => [...groupRows(rows,key).values()].map(total);
export function percentile(sorted, fraction) {
  if(!sorted.length)return null;
  const point=(sorted.length-1)*fraction, left=Math.floor(point);
  return sorted[left]+(sorted[Math.min(left+1,sorted.length-1)]-sorted[left])*(point-left);
}
export function summarize(rows) {
  const orders=totalsBy(linked(rows),row=>row.order);
  orders.sort((a,b)=>a-b);
  return {total:total(rows), print:new Set(rows.map(row=>row.job)).size, order:orders.length,
    mean:orders.length?orders.reduce((sum,value)=>sum+value,0)/orders.length:null,
    median:percentile(orders,.5)};
}

export function groupConsumption(rows, dimension, savedGroups={}) {
  const getKey=row=>dimension==='roll'?'roll:'+row.roll:
    (dimension==='manual'||dimension==='family')&&row[dimension]?'group:'+row[dimension]:row.filament||'roll:'+row.roll;
  const groups=[...groupRows(rows,getKey)].map(([key,parts])=>{
    const saved=key.startsWith('group:')?savedGroups[key.slice(6)]:null;
    const row=parts[0], tones=new Set(parts.map(part=>hex(part.color)).filter(Boolean));
    const name=(dimension!=='roll'&&row.variant_label)||row.roll_name||'Unbekanntes Filament';
    const label=saved?.name||(dimension==='roll'?`${name} · ${row.roll.slice(-8)}`:name);
    const swatch=hex(saved?.color)||(tones.size===1?[...tones][0]:defaultSwatch);
    return {key,label,swatch,parts,...summarize(parts)};
  });
  for(const matches of groupRows(groups,entry=>entry.label).values()){
    if(matches.length<2)continue;
    for(const entry of matches){
      const {color,roll}=entry.parts[0];
      entry.label+=` · ${[hex(color),roll.slice(-8)].filter(Boolean).join(' · ')}`;
    }
  }
  return groups;
}
const dayNumber = day => Date.parse(day);
const dateText = value => new Intl.DateTimeFormat('de-DE',{timeZone:'UTC',day:'2-digit',month:'2-digit',year:'numeric'}).format(value);
const shortDate = (time,options) => new Intl.DateTimeFormat('de-DE',{timeZone:'UTC',...options}).format(time);

function bucketStart(time, grain) {
  const date=new Date(time);
  if(grain==='week')return time-((date.getUTCDay()+6)%7)*DAY;
  if(grain==='month')return Date.UTC(date.getUTCFullYear(),date.getUTCMonth(),1);
  if(grain==='year')return Date.UTC(date.getUTCFullYear(),0,1);
  return time;
}
function nextBucket(time, grain) {
  const date=new Date(time);
  if(grain==='month')return Date.UTC(date.getUTCFullYear(),date.getUTCMonth()+1,1);
  if(grain==='year')return Date.UTC(date.getUTCFullYear()+1,0,1);
  return time+(grain==='week'?7:1)*DAY;
}
export function timelineBins(days, filters, requested) {
  if(!days.length)return {bins:[],grain:requested};
  let min=dayNumber(filters.from||days[0][0]), max=dayNumber(filters.to||days.at(-1)[0]);
  if(!Number.isFinite(min)||!Number.isFinite(max)||min>max)return {bins:[],grain:requested};
  const span=(max-min)/DAY+1;
  let grain=requested==='auto'?(span<=35?'day':span<=182?'week':'month'):requested;
  if(span>3650)grain='year';
  else if((grain==='day'&&span>100)||(grain==='week'&&span>520))grain='month';
  min=bucketStart(min,grain);
  const groups=new Map();
  for(const [day,mg] of days){
    const time=bucketStart(dayNumber(day),grain);
    groups.set(time,(groups.get(time)||0)+mg);
  }
  const bins=[];
  for(let time=min;time<=max;time=nextBucket(time,grain)){
    const options=grain==='year'?{year:'numeric'}:grain==='month'?{month:'short',year:'2-digit'}:{day:'numeric',month:'short'};
    bins.push({label:shortDate(time,options),title:dateText(time),value:groups.get(time)||0});
  }
  return {bins,grain};
}

const escape = value => String(value??'').replace(/[&<>"']/g,char=>({'&':'&amp;','<':'&lt;','>':'&gt;','"':'&quot;',"'":'&#39;'})[char]);
const grams = mg => mg==null?'—':number.format(mg/1000)+' g';
const percentage = value => compact.format(value)+' %';
const labelQuality = value => ({measured:'Gewogen',estimated:'Geschätzt',unknown:'Qualität unbekannt'})[value] || 'Qualität unbekannt';
const options = (entries, selection) => entries.map(([id,label])=>`<option value="${escape(id)}"${id===selection?' selected':''}>${escape(label)}</option>`).join('');
const chartSelect = (id,label,entries,selected) => `<label>${label}<select data-consumption-chart="${id}">${options(entries,selected)}</select></label>`;

function scale(max) {
  if(!(max>0))return {top:4,ticks:[0,1,2,3,4]};
  const raw=max/4,base=Math.pow(10,Math.floor(Math.log10(raw)));
  const step=([1,2,2.5,5,10].find(factor=>factor>=raw/base)||10)*base;
  const steps=Math.ceil(max/step);
  return {top:steps*step,ticks:Array.from({length:steps+1},(_,index)=>index*step)};
}
function axes(ticks,top) {
  return ticks.map(value=>`<i class="qcc-gridline" aria-hidden="true" style="--at:${100*value/top}%"></i><span class="qcc-tick" aria-hidden="true" style="--at:${100*value/top}%">${number.format(value)}</span>`).join('');
}
function bars(values,{unit,formatter,clickable=false,selected=null,height=184}) {
  if(!values.length)return '<p class="qcc-empty">Keine Verbrauchsbuchungen für diese Auswahl.</p>';
  const {top,ticks}=scale(values.reduce((max,row)=>Math.max(max,row.value||0),0));
  const grid=`--columns:${values.length};--chart-height:${height}px;--row-width:${values.length>9?values.length*(clickable?83:33):0}px`;
  const content=values.map(entry=>{
    const style=`--bar:${100*(entry.value||0)/top}%;--color:${entry.swatch||'#78b9b2'}`;
    const value=entry.value==null?'—':formatter(entry.value);
    const title=escape((entry.title||entry.label)+': '+value);
    const column=`<span class="qcc-bar" aria-hidden="true"></span>${values.length<=14?`<span class="qcc-bar-value" aria-hidden="true">${value}</span>`:''}`;
    return clickable?`<button type="button" class="qcc-column" data-consumption-group="${escape(entry.key)}" aria-pressed="${entry.key===selected}" aria-label="${title}" title="${title}" style="${style}">${column}</button>`:
      `<div class="qcc-column" role="img" aria-label="${title}" title="${title}" style="${style}">${column}</div>`;
  }).join('');
  return `<div class="qcc-unit">${unit}</div><div class="qcc-scroll"><div class="qcc-chart" style="${grid}"><div class="qcc-track">${axes(ticks,top)}<div class="qcc-columns">${content}</div></div><div class="qcc-column-names" aria-hidden="true">${values.map(entry=>`<span title="${escape(entry.label)}">${escape(entry.label)}</span>`).join('')}</div></div></div>`;
}

function cumulative(bins) {
  let total=0;
  const values=bins.map(entry=>(total+=entry.value)/1000);
  const domain=scale(Math.max(0,total/1000)), last=bins.at(-1);
  const count=Math.min(5,bins.length);
  const labels=Array.from({length:count},(_,index)=>bins[count===1?0:Math.round(index*(bins.length-1)/(count-1))]);
  return `<div class="qcc-unit">g · kumuliert</div><div class="qcc-chart" style="--columns:${count};--chart-height:132px"><div class="qcc-track qcc-cumulative">${axes(domain.ticks,domain.top)}<canvas aria-label="Kumulierter Verbrauch bis ${last.title}: ${grams(total)}" role="img" width="720" height="160" data-qcc-values="${values.join(',')}" data-qcc-max="${domain.top}"></canvas></div><div class="qcc-column-names" aria-hidden="true">${labels.map(bin=>`<span>${escape(bin.label)}</span>`).join('')}</div></div>`;
}
export function paintConsumptionCharts(root) {
  for(const canvas of root.querySelectorAll('canvas[data-qcc-values]')){
    const context=canvas.getContext('2d');
    if(!context)continue;
    const values=canvas.dataset.qccValues.split(',').map(Number),max=Number(canvas.dataset.qccMax);
    const width=canvas.width-4,height=canvas.height-4;
    context.strokeStyle='#7ed6c7';
    context.lineWidth=2.5;
    context.lineCap='round';
    context.beginPath();
    context.moveTo(2,height+2);
    values.forEach((value,i)=>context.lineTo(2+width*(i+1)/values.length,2+height*(1-value/max)));
    context.stroke();
  }
}

function distribution(rows,sample,dimension,savedGroups) {
  const source=sample==='order'?linked(rows):rows;
  const series=groupConsumption(source,dimension,savedGroups).map(({label,parts})=>({
    label,values:totalsBy(parts,sample==='order'?row=>row.order:row=>row.job).sort((a,b)=>a-b)
  })).sort((a,b)=>percentile(b.values,.5)-percentile(a.values,.5));
  if(!series.length)return '<p class="qcc-empty">Keine Vergleichswerte.</p>';
  const axis=scale(series.reduce((max,row)=>Math.max(max,row.values.at(-1)/1000),0));
  const pos=mg=>100*(mg/1000)/axis.top;
  return `<div class="qcc-boxes">${series.map(({label,values})=>{
    const median=percentile(values,.5),q1=percentile(values,.25),q3=percentile(values,.75),iqr=q3-q1;
    const central=values.filter(value=>value>=q1-1.5*iqr&&value<=q3+1.5*iqr);
    const left=central[0],right=central.at(-1);
    const small=values.length<5, dots=small?values:values.filter(value=>value<left||value>right);
    const detail=`${label}: Median ${grams(median)}, mittlere 50 % ${grams(q1)}–${grams(q3)}, n = ${values.length}`;
    return `<span>${escape(label)}</span><div class="qcc-box-track" role="img" aria-label="${escape(detail)}" title="${escape(detail)}">${small?'':`<i class="qcc-whisker" style="--left:${pos(left)}%;--width:${pos(right)-pos(left)}%"></i><i class="qcc-quartiles" style="--left:${pos(q1)}%;--width:${pos(q3)-pos(q1)}%"></i>`}<i class="qcc-median" style="--at:${pos(median)}%"></i>${dots.map(value=>`<i class="qcc-point" style="--at:${pos(value)}%"></i>`).join('')}</div><span class="qcc-small">n = ${values.length}</span>`;
  }).join('')}<div class="qcc-box-axis" aria-hidden="true">${axis.ticks.map(value=>`<span>${number.format(value)}</span>`).join('')}</div><small>g</small></div>`;
}

function drilldown(group,report,state,{orderLink,printButton}) {
  if(!group)return '<section class="qcc-panel"><h3>Drucke &amp; Kundenaufträge</h3><p class="qcc-empty">Wähle eine Säule für die Details.</p></section>';
  const prints=[...groupRows(group.parts,row=>row.job).values()].sort((a,b)=>total(b)-total(a));
  const rolls=groupConsumption(group.parts,'roll').sort((a,b)=>b.total-a.total);
  const rollList=rolls.length>1
    ?`<details class="qcc-tones" data-qcc-disclosure="tonesOpen"${state.tonesOpen?' open':''}><summary>${rolls.length} Rollen</summary>${rolls.map(roll=>`<div><span class="qcc-dot" style="--color:${roll.swatch}"></span>${escape(roll.label)}<b>${grams(roll.total)}</b></div>`).join('')}</details>`:'';
  const entries=(state.printList?prints:prints.slice(0,4)).map(parts=>{
    const row=parts[0];
    const more=groupConsumption(parts,'roll').map(roll=>`${escape(roll.label)} · ${grams(roll.total)}`).join(' · ');
    return `<li><div><strong>${escape(row.name)}</strong><small>${dateText(dayNumber(row.day))}${row.date_inferred?' · Datum abgeleitet':''} · ${escape(labelQuality(row.quality))}</small><small>${more}</small><small>${row.order?escape(row.order_title||'Kundenauftrag'):'Ohne Kundenauftrag'}</small></div><div class="qcc-druck-actions"><b>${grams(total(parts))}</b>${printButton(row.job)}${row.order?orderLink(row.order):''}</div></li>`;
  }).join('');
  return `<section class="qcc-panel qcc-drill" aria-label="Drucke der gewählten Gruppe"><h3><span class="qcc-dot" style="--color:${group.swatch}"></span>${escape(group.label)}</h3><p class="qcc-amount">${grams(group.total)}</p><p class="qcc-help">${report.total_mg?percentage(100*group.total/report.total_mg)+' der gebuchten Menge im Filter · ':''}${group.print} ${group.print===1?'Druck':'Drucke'} · ${group.order} ${group.order===1?'Kundenauftrag':'Kundenaufträge'}</p>${rollList}<ul class="qcc-print-list">${entries}</ul>${prints.length>4?`<button type="button" class="qcc-text-button" data-qcc-toggle="printList">${state.printList?'Weniger anzeigen':'Alle '+prints.length+' Drucke anzeigen'}</button>`:''}</section>`;
}

function mix(rows,state) {
  const orders=[...groupRows(linked(rows),row=>row.order)].map(([key,parts])=>({
    key, label:parts[0].order_title||key, total:total(parts),parts
  })).sort((a,b)=>b.total-a.total||a.label.localeCompare(b.label,'de'));
  const keys=Array.isArray(state.orders)?state.orders:orders.slice(0,5).map(order=>order.key);
  const selected=orders.filter(order=>keys.includes(order.key));
  const max=selected.reduce((largest,order)=>Math.max(largest,order.total),0);
  const normalized=state.composition==='%';
  const used=new Map();
  const bars=selected.map(order=>{
    const tones=groupConsumption(order.parts,'filament').sort((a,b)=>a.label.localeCompare(b.label,'de'));
    const description=tones.map(tone=>tone.label+' '+grams(tone.total)).join(', ');
    const divisor=normalized?order.total:max;
    const segments=tones.map(tone=>{
      used.set(tone.key,tone);
      return `<i style="background:${tone.swatch};width:${divisor?100*tone.total/divisor:0}%" title="${escape(tone.label+' · '+grams(tone.total))}"></i>`;
    }).join('');
    return `<div class="qcc-mix-row"><span>${escape(order.label)}</span><div class="qcc-mix-track" role="img" aria-label="${escape(description)}">${segments}</div><b>${grams(order.total)}</b></div>`;
  }).join('');
  const choices=orders.map(order=>`<label><input type="checkbox" data-consumption-order="${escape(order.key)}"${keys.includes(order.key)?' checked':selected.length>=5?' disabled':''}> ${escape(order.label)}</label>`).join('');
  return `<details class="qcc-panel qcc-mix" data-qcc-disclosure="mixOpen"${state.mixOpen?' open':''}><summary>Kundenaufträge vergleichen</summary><div class="qcc-panel-header"><span class="qcc-help">Filament je Auftrag · bis zu fünf Aufträge</span>${chartSelect('composition','Einheit',[['g','Gramm'],['%','Anteil je Auftrag']],state.composition)}</div>${orders.length?`<details class="qcc-order-picker" data-qcc-disclosure="mixPicker"${state.mixPicker?' open':''}><summary>Aufträge auswählen</summary><div>${choices}</div><button class="qcc-text-button" type="button" data-qcc-reset-orders>Meistverbrauchte Aufträge anzeigen</button></details>`:''}${bars||'<p class="qcc-help">Keine Aufträge ausgewählt.</p>'}<div class="qcc-legend">${[...used.values()].map(({label,swatch})=>`<span><i class="qcc-dot" style="--color:${swatch}"></i>${escape(label)}</span>`).join('')}</div></details>`;
}

export function renderConsumptionCharts(report,state,filters,actions) {
  const rows=report.rows||[],all=summarize(rows);
  const groups=groupConsumption(rows,state.group,report.groups);
  const sort=state.sort==='metric'?state.metric:state.sort;
  groups.sort((a,b)=>sort==='name'||sort==='reverse'?a.label.localeCompare(b.label,'de')*(sort==='reverse'?-1:1):
    (b[sort]??-1)-(a[sort]??-1)||a.label.localeCompare(b.label,'de'));
  const selected=groups.find(group=>group.key===state.groupKey)||groups[0];
  const count=['print','order'].includes(state.metric), ratio=state.metric==='total'&&state.unit==='%';
  const unit=count?metricLabels[state.metric]:ratio?'%':'g';
  const values=groups.map(group=>{
    const value=group[state.metric];
    return {...group,value:value==null?null:ratio?(all.total?100*value/all.total:0):count?value:value/1000};
  });
  const unitsDisabled=state.metric!=='total'?' disabled':'';
  const note=ratio?'100 % entsprechen den gebuchten Gramm nach allen Filtern.':
    count?'Die Gesamtzahlen oben zählen Drucke und Aufträge jeweils einmal über alle Säulen hinweg.':
    state.metric==='total'?'Die Säulenhöhe zeigt die gebuchten Gramm im gewählten Zeitraum.':
    'Je Kundenauftrag mit Buchung dieser Gruppe im gewählten Zeitraum.';
  const time=timelineBins(report.days||[],filters,state.grain);
  const grainNames={day:'Tag',week:'Woche',month:'Monat',year:'Jahr'};
  const estimated=total(rows.filter(row=>row.quality==='estimated'));
  const missing=[
    report.unknown_print_count?`${report.unknown_print_count} ohne gebuchte Menge im Zeitraum insgesamt`:'',
    report.undated_print_count?`${report.undated_print_count} historische Drucke ohne Datum`:'',
    rows.some(row=>row.date_inferred)?'Historisch abgeleitete Datumswerte in den Druckdetails':''
  ].filter(Boolean);
  return `<style>${CHART_CSS}</style>
    <section class="qcc-kpis" aria-label="Kennzahlen im gewählten Zeitraum">
      <div><small>Gebuchtes Material</small><strong>${grams(all.total)}</strong></div><div><small>Drucke</small><strong>${number.format(all.print)}</strong></div><div><small>Kundenaufträge</small><strong>${number.format(all.order)}</strong></div><div><small>Median je Kundenauftrag</small><strong>${grams(all.median)}</strong></div>
    </section>
    <div class="qcc-main">
      <section class="qcc-panel"><h3>Verbrauch nach ${groupLabels[state.group]}</h3><p class="qcc-help">Säule anklicken, um die zugehörigen Drucke zu sehen.</p>
        <div class="qcc-controls">${chartSelect('group','Gruppieren nach',Object.entries(groupLabels),state.group)}
          ${chartSelect('metric','Kennzahl',Object.entries(metricLabels),state.metric)}
          ${chartSelect('sort','Sortieren nach',Object.entries(sortLabels),state.sort)}
          <div class="qcc-segment" role="group" aria-label="Einheit">
            <button type="button" data-qcc-unit="g" aria-pressed="${!ratio&&!unitsDisabled}"${unitsDisabled}>g</button>
            <button type="button" data-qcc-unit="%" aria-pressed="${ratio}"${unitsDisabled}>%</button>
          </div>
        </div>${bars(values,{unit,formatter:ratio?percentage:count?number.format:value=>grams(value*1000),clickable:true,selected:selected?.key})}<p class="qcc-help qcc-caption">${note}</p>
      </section>
      ${drilldown(selected,report,state,actions)}
    </div>
    <div class="qcc-secondary">
      <section class="qcc-panel"><div class="qcc-panel-header"><h3>Verbrauch im Zeitverlauf</h3>
        ${chartSelect('grain','Zeitraum je Abschnitt',[['auto','Automatisch'],['day','Tag'],['week','Woche'],['month','Monat']],state.grain)}</div>
        <div class="qcc-segment" role="group" aria-label="Verlaufstyp"><button type="button" data-qcc-timeline="volume" aria-pressed="${state.timeline==='volume'}">Je Abschnitt</button><button type="button" data-qcc-timeline="cumulative" aria-pressed="${state.timeline==='cumulative'}">Kumuliert</button></div>
        ${time.bins.length?`<p class="qcc-help">Zeitabschnitt ${grainNames[time.grain]}</p>`:''}
        ${state.timeline==='cumulative'&&time.bins.length?cumulative(time.bins):
          bars(time.bins.map(bin=>({...bin,value:bin.value/1000})),{unit:'g',formatter:value=>grams(value*1000),height:132})}
      </section>
      <section class="qcc-panel"><div class="qcc-panel-header"><div><h3>Typischer Verbrauch</h3><p class="qcc-help">Median und Streuung nach ${groupLabels[state.group]}</p></div>
        ${chartSelect('sample','Vergleichseinheit',[['order','Je Kundenauftrag'],['print','Je Druck']],state.sample)}</div>
        ${distribution(rows,state.sample,state.group,report.groups)}<p class="qcc-help qcc-caption">Strich = Median · Box = mittlere 50 % · Punkte = Einzelwerte oder Ausreißer</p>
      </section>
    </div>
    ${mix(rows,state)}
    <div class="qcc-quality"><b>Datenqualität</b><span>${grams(estimated)} geschätzt</span>${missing.map(line=>`<span>${escape(line)}</span>`).join('')}<span>Purge nicht separat erfasst</span></div>`;
}

const CHART_CSS=`
.qcc-panel h3{font-size:clamp(16px,1.8vw,20px);letter-spacing:-.02em;margin:0 0 2px}
.qcc-help,.qcc-unit,.qcc-small{color:var(--secondary-text-color,#b0bbc6);font-size:12px;margin:0}
.qcc-panel label{margin:0}.qcc-panel select{min-height:36px;padding:5px 8px;font-size:13px;width:100%}
.qcc-controls{display:grid;grid-template-columns:repeat(3,minmax(0,1fr)) auto;gap:8px;margin:12px 0}
.qcc-segment{display:flex;align-items:center;gap:1px;align-self:end;width:max-content;background:var(--primary-background-color,#111923);border:1px solid var(--workspace-border);border-radius:8px;padding:2px}
.qcc-segment button,.qcc-text-button{font-size:12px;min-height:33px;padding:4px 8px;border-radius:6px;border:0;background:transparent}
.qcc-segment button[aria-pressed=true]{background:color-mix(in srgb,var(--workspace-accent) 21%,var(--workspace-panel));color:var(--primary-text-color,#fff)}
.qcc-unit{margin-top:7px;margin-bottom:4px}.qcc-scroll{overflow:auto;padding-top:8px}
.qcc-chart{min-width:var(--row-width,0px);padding-top:7px}
.qcc-track,.qcc-column-names{margin-left:41px;margin-right:2px}
.qcc-track{position:relative;height:var(--chart-height)}
.qcc-gridline{position:absolute;left:0;right:0;height:1px;bottom:var(--at);background:var(--workspace-border)}
.qcc-tick{position:absolute;right:100%;width:40px;padding-right:6px;bottom:var(--at);transform:translateY(50%);text-align:right;color:var(--secondary-text-color,#bac8d0);font-size:10px;font-variant-numeric:tabular-nums}
.qcc-columns,.qcc-column-names{display:grid;grid-template-columns:repeat(var(--columns),minmax(0,1fr));gap:4px;text-align:center;padding:0 5px}
.qcc-columns{height:100%}
.qcc-column,.qcc-column:hover{isolation:isolate;position:relative;display:block;padding:0;min-width:0;background:transparent;border:0}
.qcc-bar{position:absolute;bottom:0;left:50%;transform:translateX(-50%);width:clamp(12px,62%,92px);height:var(--bar);min-height:1px;border-radius:5px 5px 0 0;background:var(--color);border:1px solid #ffffff47}
.qcc-column[aria-pressed=true] .qcc-bar{outline:2px solid var(--workspace-accent);outline-offset:2px}
.qcc-column:focus-visible{outline-offset:0}
.qcc-bar-value{position:absolute;bottom:var(--bar);padding-bottom:4px;left:0;right:0;font-size:11px;white-space:nowrap;font-variant-numeric:tabular-nums}
.qcc-column-names{margin-top:6px;color:var(--secondary-text-color,#bac8d0);font-size:11px}
.qcc-column-names span{overflow:hidden;text-overflow:ellipsis;white-space:nowrap}
.qcc-caption{margin-top:8px}
.qcc-panel-header,.qcc-tones div{display:flex;align-items:start;justify-content:space-between;gap:8px}
.qcc-panel-header{margin-bottom:4px}.qcc-cumulative canvas{width:100%;height:100%;position:relative}
.qcc-dot{display:inline-block;width:11px;height:11px;margin-right:6px;border-radius:3px;background:var(--color);border:1px solid #ffffff6b}
.qcc-amount{font-size:29px;font-weight:650;margin:8px 0 2px;letter-spacing:-.03em}
.qcc-print-list{list-style:none;padding:0;margin:6px 0}
.qcc-print-list li{display:flex;align-items:start;justify-content:space-between;gap:8px;padding:8px 0;border-bottom:1px solid var(--workspace-border)}
.qcc-print-list li>div:first-child{min-width:0;overflow-wrap:anywhere}
.qcc-print-list small{margin:1px 0}.qcc-druck-actions{display:flex;align-items:center;gap:4px;flex-wrap:wrap;justify-content:end;white-space:nowrap}
.qcc-druck-actions .roll-action{min-width:35px;min-height:35px;padding:5px}
.qcc-tones{background:color-mix(in srgb,var(--workspace-panel) 65%,var(--primary-background-color,#0c131d));border-radius:8px;padding:4px 8px;margin:9px 0;font-size:12px}
.qcc-tones div{display:grid;grid-template-columns:auto 1fr auto;margin:5px 0}
.qcc-boxes{display:grid;grid-template-columns:minmax(47px,86px) minmax(0,1fr) 44px;gap:6px;align-items:center;margin-top:12px;font-size:11px}
.qcc-box-track{height:18px;position:relative;background:repeating-linear-gradient(90deg,transparent 0,transparent calc(25% - 1px),var(--workspace-border) calc(25% - 1px),var(--workspace-border) 25%)}
.qcc-whisker,.qcc-quartiles{position:absolute;left:var(--left);width:var(--width);background:var(--workspace-accent)}
.qcc-whisker{top:8px;height:1px}.qcc-whisker::before,.qcc-whisker::after{content:"";position:absolute;width:1px;height:7px;background:var(--workspace-accent);top:-3px}
.qcc-whisker::before{left:0}.qcc-whisker::after{right:0}
.qcc-quartiles{top:3px;height:12px;opacity:.5;border-radius:2px;min-width:1px}
.qcc-median,.qcc-point{position:absolute;left:var(--at);background:var(--primary-text-color,#f3f6f7)}
.qcc-median{top:1px;height:16px;width:2px}.qcc-point{top:6px;height:6px;width:6px;border-radius:50%;opacity:.64}
.qcc-box-axis{grid-column:2;display:flex;justify-content:space-between;color:var(--secondary-text-color,#bac8d0);font-size:10px}
.qcc-mix{margin-top:12px}.qcc-mix>summary{font-weight:650}.qcc-order-picker{margin-bottom:6px}
.qcc-order-picker>div{max-height:150px;overflow:auto;display:grid;grid-template-columns:repeat(auto-fit,minmax(150px,1fr));gap:2px 6px}
.qcc-order-picker label{white-space:normal;margin:0}.qcc-order-picker input{width:auto;min-height:0;margin:0}
.qcc-mix-row{display:grid;grid-template-columns:minmax(75px,155px) minmax(0,1fr) 70px;gap:8px;align-items:center;font-size:12px;margin:8px 0}
.qcc-mix-row span{overflow-wrap:anywhere}.qcc-mix-row b{text-align:right;font-size:12px}
.qcc-mix-track{display:flex;height:13px;border-radius:4px;overflow:hidden;background:var(--primary-background-color,#111923)}
.qcc-mix-track i{height:100%;border:1px solid #ffffff25}
.qcc-legend{display:flex;flex-wrap:wrap;gap:5px 9px;font-size:11px;color:var(--secondary-text-color,#bac8d0)}
.qcc-quality{display:flex;flex-wrap:wrap;gap:5px 14px;padding-top:8px;margin-top:12px;border-top:1px solid var(--workspace-border);font-size:12px;color:var(--secondary-text-color,#bac8d0)}
@media(max-width:640px){.qcc-controls{grid-template-columns:repeat(2,minmax(0,1fr))}.qcc-main .qcc-druck-actions .roll-action{min-width:38px;min-height:38px}.qcc-column-names,.qcc-bar-value{font-size:10px}}
`;
