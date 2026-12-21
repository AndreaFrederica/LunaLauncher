<template>
  <details v-if="connected.length" class="ls-panel">
    <summary>LittleSkin Connect</summary>
    <div class="ls-tools">
      <select v-model="chosen" :disabled="busy" aria-label="LittleSkin">
        <option v-for="a in connected" :key="a.internalId" :value="a.internalId">{{ a.profileName }}</option>
      </select>
      <button v-for="(label,key) in tabs" :key="key" :disabled="busy" :aria-pressed="tab===key" @click="load(String(key))">{{ label }}</button>
    </div>
    <p v-if="error" role="alert">{{ error }}</p>
    <progress v-if="busy" />
    <template v-if="tab && !busy">
      <div v-if="tab==='closet'" class="ls-tools">
        <select v-model="category" @change="load(tab)"><option>skin</option><option>cape</option></select>
        <input v-model.trim="search" :placeholder="zh?'搜索衣柜':'Search closet'" @keyup.enter="load(tab)" />
        <button @click="load(tab)">{{ zh?'搜索':'Search' }}</button>
      </div>
      <div v-if="['players','closet'].includes(tab)" class="ls-tools">
        <input v-if="tab==='closet'" v-model.number="tid" type="number" min="1" placeholder="Texture ID" />
        <input v-model.trim="name" :placeholder="zh?'名称':'Name'" />
        <button :disabled="!name || (tab==='closet' && !tid)" @click="prepare(tab==='players'?'create':'add',tab==='players'?{name}:{name,tid})">{{ zh?'添加':'Add' }}</button>
      </div>
      <article v-for="(row,i) in rows" :key="i">
        <strong>{{ row.name || row.item_name || row.title || row.data?.title || row.nickname || row.id }}</strong>
        <p v-for="([key,value]) in fields(row)" :key="key">{{ key }} · {{ value }}</p>
        <div v-if="['players','closet'].includes(tab)" class="ls-tools">
          <input v-model.trim="row.newName" :placeholder="zh?'新名称':'New name'" />
          <button :disabled="!row.newName" @click="prepare('rename',{id:id(row),name:row.newName})">{{ zh?'改名':'Rename' }}</button>
          <button @click="prepare(tab==='players'?'delete':'remove',{id:id(row)})">{{ zh?'移除':'Remove' }}</button>
          <template v-if="tab==='players'">
            <select v-model="category"><option>skin</option><option>cape</option></select>
            <input v-model.number="tid" type="number" min="1" placeholder="Texture ID" />
            <button :disabled="!tid" @click="prepare('equip',{id:id(row),[category]:tid})">{{ zh?'穿戴':'Equip' }}</button>
            <button @click="prepare('clear',{id:id(row),type:category})">{{ zh?'卸下':'Clear' }}</button>
          </template>
        </div>
        <button v-if="tab==='notifications' && !row.read_at" @click="prepare('read',{id:id(row)})">{{ zh?'标为已读':'Mark read' }}</button>
      </article>
      <p v-if="!rows.length && !error">{{ zh?'暂无内容':'No entries' }}</p>
      <div v-if="['closet','notifications'].includes(tab)" class="ls-tools">
        <button :disabled="page<=1" @click="load(tab,page-1)">‹</button>{{ page }}<button :disabled="!more" @click="load(tab,page+1)">›</button>
      </div>
    </template>
    <q-dialog v-model="confirming"><q-card class="q-pa-md"><strong>{{ chosenName }} · {{ pending.op }}</strong>
      <p v-for="(value,key) in pending.args" :key="key">{{ key }} · {{ value }}</p>
      <q-btn flat v-close-popup>{{ zh?'取消':'Cancel' }}</q-btn><q-btn color="primary" @click="apply">{{ zh?'确认修改':'Confirm change' }}</q-btn>
    </q-card></q-dialog>
  </details>
</template>
<script setup lang="ts">
import {computed,ref,watch} from 'vue';
import {useI18n} from 'vue-i18n';
const props=defineProps<{accounts:any[],execute:(op:string,p?:Record<string,unknown>)=>Promise<any>}>();
const emit=defineEmits<{changed:[]}>();
const {locale}=useI18n();
const zh=computed(()=>locale.value.startsWith('zh'));
const tabs=computed(()=>({user:zh.value?'用户':'User',premium:zh.value?'正版验证':'Verification',profiles:zh.value?'游戏档案':'Profiles',players:zh.value?'角色':'Players',closet:zh.value?'衣柜':'Closet',notifications:zh.value?'通知':'Notifications',announcements:zh.value?'公告':'Announcements'}));
const connected=computed(()=>props.accounts.filter(a=>a.littleSkinConnect));
const chosen=ref(''), tab=ref(''), rows=ref<any[]>([]),busy=ref(false),error=ref(''),page=ref(1),more=ref(false);
const chosenName=computed(()=>connected.value.find(a=>a.internalId===chosen.value)?.profileName);
const tid=ref<number>(),category=ref('skin'),search=ref(''),name=ref('');
const confirming=ref(false),pending=ref<{op:string,args:Record<string,unknown>}>({op:'',args:{}});
watch(connected,list=>{if(!list.some(a=>a.internalId===chosen.value)) chosen.value=list[0]?.internalId||''},{immediate:true});
let generation=0;
watch(chosen,()=>{generation++;busy.value=false;rows.value=[];tab.value='';error.value='';confirming.value=false;tid.value=undefined;name.value=search.value=''});
function fields(row:any){return Object.entries(row).filter(([k,v])=>k!=='newName' && v!=null && typeof v!=='object').concat(Object.entries(row.data||{}))}
function id(row:any){return String(row.pid??row.tid??row.id??'')}
async function load(key:string,n=1){
  if(busy.value || confirming.value)return;
  const request=++generation;
  const account=chosen.value;busy.value=true;tab.value=key;error.value='';rows.value=[];page.value=n;more.value=false;
  const args:Record<string,unknown>=key==='announcements'?{}:{account};
  if(['closet','notifications'].includes(key))args.page=n;
  if(key==='closet'){args.category=category.value;if(search.value)args.q=search.value}
  try{const data=await props.execute('account.littleskin.'+key,args);if(request!==generation || account!==chosen.value)return;
    const pagination=Array.isArray(data?.data?.data)?data.data:data;
    const items=pagination?.data??pagination;rows.value=Array.isArray(items)?items:items?[items]:[];more.value=Boolean(pagination?.next_page_url)||n<pagination?.last_page;
  }catch(e){if(request===generation)error.value=String(e)}finally{if(request===generation)busy.value=false}
}
function prepare(action:string,args:Record<string,unknown>){if(busy.value)return;pending.value={op:tab.value+'.'+action,args};confirming.value=true}
async function apply(){if(!confirming.value || busy.value)return;const request=++generation;confirming.value=false;busy.value=true;const account=chosen.value;
  try{await props.execute('account.littleskin.'+pending.value.op,{account,...pending.value.args,confirm:true});emit('changed');if(request===generation && account===chosen.value){busy.value=false;await load(tab.value,page.value)}}catch(e){if(request===generation)error.value=String(e)}finally{if(request===generation)busy.value=false}
}
</script>
<style scoped>
.ls-panel{padding:14px;border:1px solid var(--pcl-border, #8885);border-radius:var(--pcl-radius, 10px);background:var(--pcl-card, transparent);color:var(--pcl-text, inherit);margin-block:12px;overflow-wrap:anywhere}summary{cursor:pointer;font-weight:600}.ls-tools{display:flex;gap:8px;flex-wrap:wrap;align-items:center;margin:12px 0}.ls-panel :is(button,input,select){color:inherit;background:var(--pcl-hover, #8882);padding:6px 10px;border:1px solid var(--pcl-border, #8885);border-radius:6px;max-width:100%}.ls-panel button{cursor:pointer}.ls-panel button[aria-pressed=true]{background:var(--pcl-selected, #238bc24a);border-color:var(--pcl-c3, #238bc2)}.ls-panel :disabled{opacity:.5}article{border-top:1px solid var(--pcl-border, #8884);padding:12px 0}article p{margin:3px 0;white-space:pre-wrap}
</style>
