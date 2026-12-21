const assert = require('node:assert/strict');
const path = require('node:path');
let Card;
global.customElements = {get(){}, define(name, klass) {assert.equal(name,'quack-loading-recipes'); Card=klass;}};
global.HTMLElement = class {
  set id(value) { this.attrId = String(value); }
  get id() { return this.attrId || ''; }
  attachShadow() {this.shadowRoot = {addEventListener(){}};}
};
global.window = {QuackNfc:{clientKey:()=> 'a'.repeat(64)}};
global.localStorage = {};
global.location = {href:'http://localhost/dashboard-filament/loading?recipe=test'};
require(path.join(__dirname,'../custom_components/quack_materials/loading_recipes.js'));

(async () => {
  const ui = new Card();
  const calls = [];
  const row = {slot:'A3', spool_uuid:'72f90000', label:'SUNLU <PLA>', state:'load', slot_revision:3, present:false};
  const plan = {name:'<test>', plate:1, slots:['A1','A2','A3','A4'], mine:true, state:'active', revision:2, rows:[row]};
  ui.ha = {user:{id:'u'},callApi:async (method,url,data)=>{
    assert.equal(method,'POST');
    assert.equal(url,'quack_materials/v1/loading-recipes');
    calls.push(data);
    if (data.action === 'list') return {recipes:[]};
    return structuredClone(plan);
  }};
  global.location.href = 'http://localhost/dashboard-filament/loading';
  ui.navigate();
  await new Promise(resolve => setImmediate(resolve));
  assert.equal(calls.at(-1).action, 'list');
  assert.equal(ui.id, '');
  assert.match(ui.html,/In QuackSlicer/);
  ui.recipeId='test';
  await ui.refresh();
  assert.match(ui.html,/SUNLU &lt;PLA&gt;/);
  assert.match(ui.html,/NFC-Tag scannen.*iPhone/s);
  assert.doesNotMatch(ui.html,/<test>/);
  await ui.act('manual');
  assert.doesNotMatch(ui.html,/Oberkante/);
  assert.match(ui.html,/data-action="confirm"[^>]+disabled/);
  row.present=true;
  await ui.refresh();
  assert.doesNotMatch(ui.html,/data-action="confirm"[^>]+disabled/);
  await ui.act('confirm');
  assert.equal(calls.at(-1).method,'Manuell');
  assert.equal(calls.at(-1).slot_revision,3);
  assert.equal(calls.at(-1).placed,true);
  row.scan='waiting';
  await ui.act('arm');
  assert.match(ui.html,/90 Sekunden/);
  assert.match(ui.html,/Oberkante.*iPhone.*NFC-Tag/s);
  assert.match(ui.html,/Mitteilung.*Home Assistant/s);
  assert.match(ui.html,/#72f90000 in A3 eingelegt/);
  assert.doesNotMatch(ui.html,/data-action="confirm"/);
  row.scan='wrong';
  await ui.refresh();
  assert.match(ui.html,/Falsche Rolle/);
  assert.doesNotMatch(ui.html,/data-action="confirm"/);
  row.scan='match';
  await ui.refresh();
  assert.match(ui.html,/NFC stimmt/);
  assert.doesNotMatch(ui.html,/Oberkante/);
  assert.match(ui.html,/Tippe auf.*#72f90000 in A3 eingelegt/s);
  await ui.act('confirm');
  assert.equal(calls.at(-1).method,'NFC');
  plan.mine=false;
  await ui.refresh();
  assert.match(ui.html,/übernehmen/);
  assert.doesNotMatch(ui.html,/data-action="confirm"/);
  console.log('Loading recipe card passed');
})().catch(err=>{console.error(err);process.exitCode=1;});
