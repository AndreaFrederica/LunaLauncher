// Replay only the PCL row helpers; no Vue runtime, build or DOM required.
import { readFileSync, writeFileSync } from 'node:fs';
import { createHash } from 'node:crypto';
import { strict as assert } from 'node:assert';
import { runInNewContext } from 'node:vm';
const read = path => readFileSync(new URL(path, import.meta.url), 'utf8');
const kinds = ['mods','coremods','nilmods'];
const versions = ['old','new'];
const cases = [...versions,'new-lock'];
const api = Object.fromEntries(cases.map(v => [v,JSON.parse(read(`p04-${v}.json`))]));
const report = {sources:{}, replay:{}, compared:0, extraFolders:{}, cold:{}};
const project = rows => rows.filter(x=>x.type==='archive').map(({lockUpdate,...x})=>x).sort((a,b)=>a.id.localeCompare(b.id));
report.compared={};
report.apiErrors={};
for (const backend of cases) {
  const data=api[backend];
  report.apiErrors[backend]=data.errors;
  const delta=report.compared[backend]={matched:0,missing:[],extra:[],changed:[]};
  for (const [name,pages] of Object.entries(api.old.stages)) {
    for(const k of kinds) {
      const expected=project(pages[k]), actual=project(data.stages[name][k]);
      for(const x of expected) {
        const row=actual.find(r=>r.id===x.id);
        const ref=`${name}/${k}/${x.id}`;
        if(!row) delta.missing.push(ref);
        else if(JSON.stringify(row)!==JSON.stringify(x)) delta.changed.push(ref);
        else delta.matched++;
      }
      for(const x of actual) if(!expected.some(r=>r.id===x.id)) delta.extra.push(`${name}/${k}/${x.id}`);
    }
  }
  assert.deepEqual(data.install.before,data.install.copy);
  assert.deepEqual(data.install.before,data.install.after);
  report.extraFolders[backend]=Object.fromEntries(Object.entries(data.stages).map(([stage,pages])=>[stage,kinds.filter(k=>pages[k].some(x=>x.id==='.index'))]));
  report.cold[backend]=kinds.flatMap(k=>data.cold[k].filter(x=>x.type==='archive'&&!x.resolved).map(x=>`${k}/${x.id}`));
}
for (const client of versions) {
  const path=(client==='old'?'../../../../luna11-base/PrismLauncher/':'../../')+'neo-ui/src/themes/pcl/pages/instance/PclInstanceResourceView.vue';
  const src=read(path);
  const helpers=['resourceRef','mergeResources','statusLabel'].map(name=>{
    const start=src.indexOf(`function ${name}(`);
    assert(start>=0);
    const end=src.indexOf('\n}',start);
    assert(end>start);
    return src.slice(start,end+2).replace(/: any(\[\])?\)/g,')');
  });
  const versionExpr=src.match(/\[t\('resource.detailVersion'\), ([^\]]+)\]/)[1];
  report.sources[client]={sha256:createHash('sha256').update(src).digest('hex'),versionExpr};
  for (const backend of cases) {
    const data=api[backend];
    let count=0, locked=0;
    for (const kind of kinds) {
      const resources={value:[]};
      const f=runInNewContext(helpers.join('\n')+`\n({resourceRef,mergeResources,statusLabel,version:item=>${versionExpr}})`,{resources,t:key=>key});
      for (const [stage,pages] of Object.entries({cold:data.cold,...data.stages})) {
        const rows=pages[kind];
        const reordered=structuredClone(rows).reverse().map(x=>Object.fromEntries(Object.entries(x).reverse()));
        resources.value=f.mergeResources(reordered);
        assert.equal(resources.value.length,rows.length);
        for (const x of rows.filter(x=>x.type==='archive')) {
          const hits=resources.value.filter(r=>f.resourceRef(r)===x.id);
          assert.equal(hits.length,1);
          const row=hits[0];
          for (const field of ['name','fileName','enabled','modId','originalFileName','status','version']) assert.equal(row[field],x[field]);
          assert.equal(row.metadata?.projectId,x.metadata?.projectId);
          assert.equal(f.version(row),x.version||x.metadata?.version||'—');
          assert.equal(f.statusLabel(row),x.metadata?'resource.statusInstalled':'resource.statusNoMetadata');
          if(client==='new') assert.equal(row.lockUpdate,!!x.metadata&&!!x.lockUpdate);
          if(row.lockUpdate) locked++;
          count++;
        }
      }
    }
    report.replay[`${client}-client/${backend}-api`]={archiveReads:count,rowsWithLockFlagTrue:locked};
  }
}
writeFileSync(new URL('p04-compat.json',import.meta.url),JSON.stringify(report,null,2)+'\n');
console.log(report);

if(Object.values(report.apiErrors).some(errors=>errors.length)||Object.values(report.compared).some(d=>d.missing.length||d.extra.length||d.changed.length)) process.exitCode=1;
