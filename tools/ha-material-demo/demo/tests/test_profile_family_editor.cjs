const fs = require('node:fs');
const vm = require('node:vm');
const assert = require('node:assert/strict');
let Card, prompt, accepted = false, calls = [];
const context = { HTMLElement: class {}, customElements:{define:(_,c)=>Card=c},
  window:{confirm:text=>{prompt=text;return accepted;}}, crypto:require('node:crypto').webcrypto };
vm.runInNewContext(fs.readFileSync(process.argv[2]||require('node:path').join(__dirname,'../custom_components/quack_materials/inventory.js'),'utf8'),context);
const card = Object.create(Card.prototype);
const key='P2S|0.8|high_flow';
const make=(uuid,group,hash)=>({uuid,profile_family_uuid:group,product:uuid,color:'#ffffff',
  material_type:'PLA',status:'active',material_profile_variants:{[key]:{name:'Basic',sha256:hash}}});
const a=make('Pink','first','aa'), b=make('White','first','aa'), c=make('Orange','other','bb');
card.data={revision:12,can_edit:true,spools:[a,b,c],published_material_profiles:[]};
card.editor=(_,fields,submit)=>submit;
card.api=async (action,payload)=>calls.push({action,payload});
card.refresh=async()=>{};
(async()=>{
  assert.match(card.nozzleProfiles(a),/Namenskonflikt/);
  const edit=card.profileVariantEditor('profile-variant-delete',a.uuid+'|'+key);
  await edit(new Map());
  assert.equal(calls.length,0);
  assert.match(prompt,/White/);
  accepted=true;
  await edit(new Map());
  assert.deepEqual([...calls[0].payload.family_review.members],['Pink','White']);
  await card.familyEditor(a)(new Map([['family','other']]));
  assert.match(prompt,/Konflikt/);
  assert.equal(calls[1].payload.family_target,'other');
  await card.familyEditor(a)(new Map([['family','']]));
  assert.equal(calls[2].payload.family_target,null);
  const white=make('WhiteRef','basic','p08'), pink=make('Pink','pink','other');
  const standard=make('Other material','petg','foreign');
  standard.material_type='PETG';
  const archived=make('Archived','archived','archived');
  archived.status='archived';
  for(const r of [white,pink,standard,archived])r.manufacturer='SUNLU';
  white.material_profile_variants={};
  pink.material_profile_variants={};
  for(const [d,flow,r] of [['0.4','high_flow',white],['0.8','high_flow',white],
      ['0.2','standard',pink],['0.6','standard',pink]]){
    r.material_profile_variants['Bambu Lab P2S|'+d+'|'+flow]={
      name:'SUNLU PLA Basic @Bambu Lab P2S '+d+' nozzle',sha256:'sha'+d};
  }
  card.data.spools=[white,pink,standard,archived];
  await card.familyGroup(white)({getAll:()=>['Pink','Archived','Other material']});
  assert.deepEqual([...calls[3].payload.family_plan.members],['WhiteRef','Pink']);
  assert.equal(Object.keys(calls[3].payload.family_plan.variants).length,4);
  assert.equal(calls[3].payload.family_plan.variants['Bambu Lab P2S|0.8|standard'],undefined);
  assert.match(prompt,/Pink/);
  console.log('HA family editor OK');
})().catch(error=>{console.error(error);process.exitCode=1;});
