const fs=require('node:fs'),vm=require('node:vm'),assert=require('node:assert/strict');
const context={window:{},URL,crypto:require('node:crypto').webcrypto,HTMLElement:class{},customElements:{define(){}},location:{href:'http://localhost/'}};
vm.runInNewContext(fs.readFileSync('demo/custom_components/quack_materials/inventory.js','utf8')+';globalThis.Card=QuackInventoryCard;',context);
(async()=>{
  const card=Object.create(context.Card.prototype),a='11111111-1111-4111-8111-111111111111',b='22222222-2222-4222-8222-222222222222',job='33333333-3333-4333-8333-333333333333';
  card.data={revision:8,can_edit:true,rest_v1_routes:true,spools:[{uuid:a,product:'Rolle A',remaining_mg:2000},{uuid:b,product:'Rolle B',remaining_mg:80000}],
    slots:[{id:'A1'}],orders:[],jobs:[{uuid:job,state:'needs_review',stockless_attempt:true,observed_outcome:'finish'}]};
  const requests=[];let submit;
  card.refresh=async()=>{};
  card.editor=(title,body,callback,options)=>{
    assert.match(body,/Nachfolgerrolle \(optional\)/);assert.equal(options.submitLabel,'Verbrauch buchen');submit=callback;
  };
  card.api=async(path,body)=>{requests.push({path,body});return {}};
  await card.handle('reconcile',job);
  const form=new Map([['spool_uuid',a],['slot','A1'],['grams','2,0'],['outcome','completed'],['quality','measured']]);
  await submit(form);
  assert.equal(requests[0].path,'v1/print-jobs/'+job+'/settlements');
  assert.equal(requests[0].body.consumed_mg,2000);
  assert.equal(requests[0].body.confirmed,true);
  assert.equal(requests[0].body.successor_spool_uuid,undefined);
  await card.handle('reconcile',job);
  form.set('successor_spool_uuid',b);assert.throws(()=>submit(form),/Verbrauch/);
  form.set('successor_grams','0');await submit(form);await submit(form);
  assert.equal(requests[1].body.successor_spool_uuid,b);
  assert.equal(requests[1].body.successor_consumed_mg,0);
  assert.equal(requests[1].body.request_key,requests[2].body.request_key);
  card.data.rest_v1_routes=false;
  await submit(form);
  assert.equal(requests[3].path,'action/reconcile_observed');
  assert.equal(requests[3].body.job_uuid,job);
  console.log('PASS optional successor, zero grams, no duplicate receipts, and legacy route fallback');
})().catch(err=>{console.error(err);process.exitCode=1;});
