const fs = require('node:fs');
const vm = require('node:vm');
const assert = require('node:assert/strict');
let Card,review,request;
const context = { HTMLElement:class {}, customElements:{define:(_,c)=>Card=c},
  window:{confirm:text=>{review=text;return true;}}, crypto:require('node:crypto').webcrypto };
vm.runInNewContext(fs.readFileSync(process.argv[2],'utf8'),context);
const card = Object.create(Card.prototype);
const input=JSON.parse(fs.readFileSync(0,'utf8'));
card.data={revision:input.revision,can_edit:true,spools:input.spools,published_material_profiles:[]};
card.editor=(_,fields,submit)=>({fields,submit});
card.api=async(action,payload)=>{assert.equal(action,'profile_variant');request=payload;};
card.refresh=async()=>{};
(async()=>{
  const roll=card.roll(input.master);
  const {fields,submit}=card.familyGroup(roll);
  const checked=[...fields.matchAll(/name="member" value="([^"]+)" checked/g)].map(m=>m[1]);
  await submit({getAll:()=>input.select||checked});
  assert.equal(request.uuid,input.master);
  for(const id of request.family_plan.members)assert.ok(review.includes(id.slice(0,8)));
  process.stdout.write(JSON.stringify(request));
})().catch(err=>{console.error(err);process.exitCode=1;});
