<template>
  <section v-if="bridge" class="display-editor">
    <div class="rowline"><strong>游戏画面</strong><button type="button" :disabled="busy" @click="toggle">{{ open ? '收起' : '调整画面' }}</button></div>
    <div v-if="!open" class="summary">{{ inherited ? '跟随全局 · ' : '' }}{{ output.rw }} × {{ output.rh }} 渲染 · 窗口 {{ active[3] }}%</div>
    <template v-if="open">
      <label v-if="instance" class="rowline">跟随全局显示设置<input v-model="inherit" type="checkbox" /></label>
      <div ref="stage" class="stage" :class="{readonly:inherit}" :style="{aspectRatio: box.w + '/' + box.h}" @pointerdown="start" @pointermove="drag" @lostpointercapture="gesture = null">
        <div class="scene" :style="sceneStyle">
          <svg viewBox="0 0 400 180" preserveAspectRatio="xMidYMid slice" aria-hidden="true">
            <rect width="400" height="180" fill="#89c8ef"/><circle cx="307" cy="41" r="19" fill="#ffefae"/>
            <path d="M0 89 66 31 120 85 180 44 252 99 323 71 400 99V180H0" fill="#668ab1"/>
            <path d="m42 52 24-21 30 30-27-11-10 6-6-7zM150 65l30-21 32 24-22-6-9 5-10-9z" fill="#e1f3ff"/>
            <path d="M0 81 70 103 148 84 230 110 307 93 400 108V180H0" fill="#337976"/>
            <path d="M0 111 128 123 230 110 340 125 400 102V180H0" fill="#73af6b"/>
            <path d="M230 110 163 136 229 180H110l24-47z" fill="#e7c289"/>
            <path d="M40 144 60 87 80 144ZM72 129 87 82 102 129ZM298 147 322 81 346 147Z" fill="#194e51"/>
          </svg>
          <span class="cross">+</span><span v-if="!inherit" class="grip">↘</span>
        </div>
      </div>
      <small>横屏 {{ box.w }} × {{ box.h }} · 显示 {{ box.dw }} × {{ box.dh }}<br/>
        渲染 {{ box.rw }} × {{ box.rh }} · 显示倍率 {{ (box.dw/box.rw).toFixed(2) }}×<br/>{{ inherit ? '关闭跟随可独立调整此实例。' : '拖动画面调整位置，拖右下角缩放。平板浮窗按实际可用区域计算。' }}</small>
      <fieldset v-if="!inherit" :disabled="busy">
        <div class="rowline"><b>渲染分辨率</b><span>原生像素量的 {{ Math.round(100*box.rw*box.rh/box.w/box.h) }}%</span></div>
        <div class="choices">
          <button v-for="p in [50,75,100,0]" :key="p" type="button" :aria-pressed="draft[0]===p" @click="setMode(p)">{{ p===0?'自定义':p===100?'原生':p+'%' }}</button>
        </div>
        <label v-if="draft[0]" class="rowline">比例 {{ draft[0] }}%<input v-model.number="draft[0]" type="range" min="30" max="100" /></label>
        <template v-else>
          <div class="choices"><button v-for="p in sizes" :key="p[0]" :aria-pressed="p[0]===draft[1] && p[1]===draft[2]" type="button" @click="draft[1]=p[0]; draft[2]=p[1]">{{ p.join('×') }}</button></div>
          <div class="dims"><input v-model.number="draft[1]" type="number" inputmode="numeric" aria-label="渲染宽度"/> × <input v-model.number="draft[2]" type="number" inputmode="numeric" aria-label="渲染高度"/></div>
          <small v-if="invalid">宽度 480–4096，高度 270–2160，宽度不能小于高度。预览显示已保存的设置。</small>
        </template>
        <label class="rowline">窗口 {{ draft[3] }}%<input v-model.number="draft[3]" type="range" min="40" max="100" /></label>
        <small>降低渲染分辨率可减少 GPU 负载。窗口缩放保持画面比例，不改变渲染像素量。</small>
        <div class="choices"><button type="button" @click="draft[4]=draft[5]=50">居中</button><button type="button" @click="draft=defaults()">恢复默认</button></div>
      </fieldset>
      <div class="choices"><button type="button" @click="open=false">取消</button><button class="apply" type="button" :disabled="busy || (!inherit && invalid)" @click="apply">保存，下次启动生效</button></div>
    </template>
  </section>
</template>
<script setup lang="ts">
import { computed, ref, watch } from 'vue';
type Spec = [number,number,number,number,number,number];
const props = defineProps<{ value:string; global:string; instance?:string; busy:boolean }>();
const emit = defineEmits<{ save:[value:string] }>();
const bridge = (window as Window & { LunaDisplay?: { preview(spec:string):string } }).LunaDisplay;
const defaults = ():Spec => [75,1280,720,100,50,50];
const sizes: [number,number][] = [[960,540],[1280,720],[1920,1080]];
const stage = ref<HTMLElement>();
const open = ref(false), inherit = ref(false), draft = ref<Spec>(defaults());
const inherited = computed(()=>!!props.instance && props.value==='inherit');
const active = computed(()=>{
  const v=(inherited.value ? props.global : props.value).split(',').map(Number);
  return v.length===6 && v.every(Number.isInteger) ? v as Spec : defaults();
});
function preview(spec:Spec) {
  const [w,h,rw,rh,dw,dh,x,y]=bridge!.preview(spec.join(',')).split(',').map(Number) as [number,number,number,number,number,number,number,number];
  return {w,h,rw,rh,dw,dh,x,y};
}
const output = computed(()=>preview(active.value));
const invalid = computed(()=>{
  const [,w,h]=draft.value;
  return !Number.isInteger(w)||!Number.isInteger(h)||w<480||w>4096||h<270||h>2160||w<h;
});
const box = computed(()=>inherit.value ? preview(props.global.split(',').map(Number) as Spec) : invalid.value ? output.value : preview(draft.value));
const sceneStyle = computed(()=>{
  const {w,h,x,y,dw,dh}=box.value;
  return {left:x*100/w+'%',top:y*100/h+'%',width:dw*100/w+'%',height:dh*100/h+'%'};
});
watch(()=>[props.instance,props.value,props.global],()=>{open.value=false});
function toggle(){
  draft.value=[...active.value];inherit.value=inherited.value;open.value=!open.value;
}
function setMode(percent:number){
  if(invalid.value) [draft.value[1],draft.value[2]]=[1280,720];
  draft.value[0]=percent;
}
function apply(){
  emit('save',inherit.value?'inherit':draft.value.join(','));open.value=false;
}
let gesture: {id:number; x:number; y:number; scale:number; resize:boolean; initial:ReturnType<typeof preview>} | null=null;
function start(e:PointerEvent){
  if(inherit.value || invalid.value || !e.isPrimary || !(e.target as Element).closest('.scene'))return;
  stage.value!.setPointerCapture(e.pointerId);
  gesture={id:e.pointerId,x:e.clientX,y:e.clientY,scale:draft.value[3],resize:!!(e.target as Element).closest('.grip'),initial:box.value};
}
function drag(e:PointerEvent){
  if(!gesture || gesture.id!==e.pointerId)return;
  const {x,y,dw,dh,w,h}=gesture.initial;
  const dx=(e.clientX-gesture.x)*w/stage.value!.clientWidth,dy=(e.clientY-gesture.y)*h/stage.value!.clientHeight;
  const percent=(n:number,min=0)=>Math.max(min,Math.min(100,Math.round(n)));
  if(gesture.resize) draft.value[3]=percent(gesture.scale*(1+(dx*dw+dy*dh)/(dw*dw+dh*dh)),40);
  const b=box.value;
  draft.value[4]=w===b.dw?50:percent((x+(gesture.resize?0:dx))*100/(w-b.dw));
  draft.value[5]=h===b.dh?50:percent((y+(gesture.resize?0:dy))*100/(h-b.dh));
}
</script>
<style scoped>
.display-editor,fieldset{display:grid;gap:10px;min-width:0;margin:0;padding:0;border:0}
.display-editor{border-block:1px solid #8884;padding:12px 0}
.rowline,.choices,.dims{display:flex;align-items:center;justify-content:space-between;gap:6px;flex-wrap:wrap}
.summary,small{font-size:12px;opacity:.82;line-height:1.6}
.stage{position:relative;overflow:hidden;background:#111723;border-radius:10px;width:100%;touch-action:none;user-select:none}
.stage.readonly{touch-action:pan-y}.readonly .scene{cursor:default}
.scene{position:absolute;cursor:move;overflow:hidden;outline:1px solid white;outline-offset:-1px}
.scene svg{width:100%;height:100%;display:block}.cross,.grip{position:absolute;color:white;font-size:21px;text-shadow:0 1px 2px #0008}
.cross{top:50%;left:50%;transform:translate(-50%,-50%)}.grip{bottom:0;right:0;width:36px;height:36px;line-height:36px;text-align:center;border-radius:10px 0 0 0;background:#172031aa;cursor:nwse-resize}
button,.dims input{font:inherit;font-size:13px;color:inherit;border:1px solid #8886;border-radius:8px;min-height:40px;padding:5px 8px;background:transparent}
.choices button,.dims input{flex:1;min-width:0}.dims input{width:40%;text-align:center}
button[aria-pressed=true],.apply{background:var(--q-primary,#4473ac);color:white;border-color:transparent}
input[type=range]{width:59%;min-height:34px}input[type=checkbox]{width:22px;height:22px}
</style>
