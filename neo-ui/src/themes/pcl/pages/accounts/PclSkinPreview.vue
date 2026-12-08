<template>
  <div class="pcl-skin-preview">
    <img
      v-if="src"
      v-show="mode === '2d'"
      :key="src"
      :src="src"
      class="pcl-skin-2d"
      :alt="t('pcl.skinPreview.alt')"
      @load="readSkinSize"
    />
    <div
      v-if="mode === '3d'"
      class="pcl-skin-3d"
      role="group"
      tabindex="0"
      :aria-label="t('pcl.skinPreview.rotate')"
      :title="t('pcl.skinPreview.rotate')"
      :class="{ dragging: activePointer !== null }"
      @pointerdown="startRotation"
      @pointermove="dragRotation"
      @pointerup="stopRotation"
      @pointercancel="stopRotation"
      @lostpointercapture="stopRotation"
      @keydown.left.prevent="rotate(-15, 0)"
      @keydown.right.prevent="rotate(15, 0)"
      @keydown.up.prevent="rotate(0, -10)"
      @keydown.down.prevent="rotate(0, 10)"
    >
      <div class="pcl-skin-model" :style="{ transform: `rotateX(${pitch}deg) rotateY(${yaw}deg)` }">
        <div
          v-for="part in parts"
          :key="part.name"
          class="pcl-skin-part"
          :class="`part-${part.name}`"
          :style="partStyle(part)"
        >
          <div
            v-for="face in faces"
            :key="face"
            class="pcl-skin-face"
            :class="`face-${face}`"
            :style="faceStyle(part, face)"
          />
        </div>
      </div>
    </div>
    <div class="pcl-skin-preview__modes">
      <button type="button" :disabled="!src" :aria-pressed="mode === '2d'" @click="mode = '2d'">{{ t('ui.view2d') }}</button>
      <button type="button" :aria-pressed="mode === '3d'" @click="mode = '3d'">{{ t('ui.view3d') }}</button>
    </div>
  </div>
</template>

<script setup lang="ts">
import { computed, ref, watch } from 'vue';
import { useI18n } from 'vue-i18n';

const props = defineProps<{ src?: string; variant?: string; capeSrc?: string }>();
const { t } = useI18n();
const mode = ref<'2d' | '3d'>(props.src ? '2d' : '3d');
const skinHeight = ref<32 | 64>();
const yaw = ref(24);
const pitch = ref(-8);
const activePointer = ref<number | null>(null);
let lastX = 0;
let lastY = 0;

const faces = ['front', 'back', 'right', 'left', 'top', 'bottom'] as const;
type Face = typeof faces[number];

interface Part {
  name: string;
  w: number;
  h: number;
  d: number;
  x: number;
  y: number;
  u: number;
  v: number;
  inflate?: number;
  mirrored?: boolean;
}

watch(() => props.src, (src) => {
  skinHeight.value = undefined;
  if (!src) mode.value = '3d';
}, { flush: 'sync' });

function readSkinSize(event: Event) {
  const image = event.currentTarget as HTMLImageElement;
  if (image.naturalWidth === image.naturalHeight) skinHeight.value = 64;
  else if (image.naturalWidth === image.naturalHeight * 2) skinHeight.value = 32;
}

const parts = computed(() => {
  const result: Part[] = [];
  if (props.src && skinHeight.value) {
    const legacy = skinHeight.value === 32;
    const arm = !legacy && props.variant?.toLowerCase() === 'slim' ? 3 : 4;
    const shoulder = 4 + arm / 2;
    const base: Part[] = [
      { name: 'head', w: 8, h: 8, d: 8, x: 0, y: -12, u: 0, v: 0 },
      { name: 'body', w: 8, h: 12, d: 4, x: 0, y: -2, u: 16, v: 16 },
      { name: 'right-arm', w: arm, h: 12, d: 4, x: -shoulder, y: -2, u: 40, v: 16 },
      { name: 'left-arm', w: arm, h: 12, d: 4, x: shoulder, y: -2, u: 32, v: 48 },
      { name: 'right-leg', w: 4, h: 12, d: 4, x: -2, y: 10, u: 0, v: 16 },
      { name: 'left-leg', w: 4, h: 12, d: 4, x: 2, y: 10, u: 16, v: 48 },
    ];
    if (legacy) {
      base[3] = { ...base[3], u: 40, v: 16, mirrored: true };
      base[5] = { ...base[5], u: 0, v: 16, mirrored: true };
    }
    result.push(...base, { ...base[0], name: 'hat', u: 32, inflate: 1 });
    if (!legacy) {
      const layers = [
        { name: 'jacket', u: 16, v: 32 },
        { name: 'right-sleeve', u: 40, v: 32 },
        { name: 'left-sleeve', u: 48, v: 48 },
        { name: 'right-trouser', u: 0, v: 32 },
        { name: 'left-trouser', u: 0, v: 48 },
      ];
      result.push(...layers.map((layer, index) => ({ ...base[index + 1], ...layer, inflate: 0.5 })));
    }
  }
  if (props.capeSrc) result.push({ name: 'cape', w: 10, h: 16, d: 1, x: 0, y: 0, u: 0, v: 0 });
  return result;
});

function units(value: number) {
  return `calc(${value} * var(--skin-pixel))`;
}

function partStyle(part: Part) {
  const inflate = part.inflate ?? 0;
  return {
    '--x': units(part.x),
    '--y': units(part.y),
    '--w': units(part.w + inflate),
    '--h': units(part.h + inflate),
    '--d': units(part.d + inflate),
  };
}

function faceStyle(part: Part, face: Face) {
  const { w, h, d, u, v } = part;
  const side = face === 'right' || face === 'left';
  const cap = face === 'top' || face === 'bottom';
  const atlasFace = part.mirrored && side ? (face === 'right' ? 'left' : 'right') : face;
  // Minecraft's UV strip starts on the character's right (viewer left).
  const offsets = { right: 0, front: d, left: d + w, back: 2 * d + w, top: d, bottom: d + w };
  const src = part.name === 'cape' ? props.capeSrc : props.src;
  const atlasHeight = part.name === 'cape' ? 32 : (skinHeight.value ?? 64);
  const faceWidth = side ? d : w;
  const faceHeight = cap ? d : h;
  return {
    width: side ? 'var(--d)' : 'var(--w)',
    height: cap ? 'var(--d)' : 'var(--h)',
    '--texture': `url("${src?.replace(/["\\\n\r\f]/g, encodeURIComponent)}")`,
    '--atlas-width': `${100 * 64 / faceWidth}%`,
    '--atlas-height': `${100 * atlasHeight / faceHeight}%`,
    // CSS positions a background percentage over the difference between the face and image sizes.
    '--u': `${100 * (u + offsets[atlasFace]) / (64 - faceWidth)}%`,
    '--v': `${100 * (v + (cap ? 0 : d)) / (atlasHeight - faceHeight)}%`,
    '--flip-x': part.mirrored ? -1 : 1,
    '--flip-y': face === 'bottom' ? -1 : 1,
  };
}

function rotate(dx: number, dy: number) {
  yaw.value = (yaw.value + dx) % 360;
  pitch.value = Math.max(-85, Math.min(85, pitch.value + dy));
}

function startRotation(event: PointerEvent) {
  if (event.button !== 0 || activePointer.value !== null) return;
  const stage = event.currentTarget as HTMLElement;
  stage.setPointerCapture(event.pointerId);
  activePointer.value = event.pointerId;
  lastX = event.clientX;
  lastY = event.clientY;
}

function dragRotation(event: PointerEvent) {
  if (event.pointerId !== activePointer.value) return;
  rotate((event.clientX - lastX) * 0.7, (lastY - event.clientY) * 0.7);
  lastX = event.clientX;
  lastY = event.clientY;
}

function stopRotation(event: PointerEvent) {
  if (event.pointerId === activePointer.value) activePointer.value = null;
}
</script>

<style scoped>
.pcl-skin-preview {
  position: relative;
  width: 100%;
  max-width: 320px;
  aspect-ratio: 1;
  margin: 2px 0 12px;
  overflow: hidden;
  container-type: inline-size;
  border: 1px solid var(--pcl-card-border);
  border-radius: 5px;
  background:
    repeating-conic-gradient(var(--pcl-c6) 0% 25%, var(--pcl-c7) 0% 50%) 50% / 16px 16px;
}

.pcl-skin-2d,
.pcl-skin-3d {
  position: absolute;
  inset: 0;
  width: 100%;
  height: 100%;
}

.pcl-skin-2d {
  object-fit: contain;
  image-rendering: pixelated;
}

.pcl-skin-3d {
  --skin-pixel: min(7px, 2.28cqw);
  perspective: 900px;
  perspective-origin: 50% 48%;
  cursor: grab;
  touch-action: none;
}

.pcl-skin-3d.dragging {
  cursor: grabbing;
}

.pcl-skin-3d:focus-visible {
  outline: 2px solid var(--pcl-c3);
  outline-offset: -2px;
}

.pcl-skin-model,
.pcl-skin-part {
  position: absolute;
  width: 0;
  height: 0;
  transform-style: preserve-3d;
  pointer-events: none;
}

.pcl-skin-model {
  left: 50%;
  top: 48%;
}

.pcl-skin-part {
  left: 0;
  top: 0;
  transform: translate3d(var(--x), var(--y), 0);
}

.part-cape {
  /* Rotate around the shoulders, with the front atlas panel facing out. */
  transform: translate3d(0, calc(-8 * var(--skin-pixel)), calc(-3 * var(--skin-pixel)))
    rotateX(-12deg) translateY(calc(8 * var(--skin-pixel))) rotateY(180deg);
}

.pcl-skin-face {
  position: absolute;
  left: 0;
  top: 0;
  backface-visibility: hidden;
  overflow: hidden;
}

.pcl-skin-face::before {
  position: absolute;
  inset: 0;
  content: '';
  background-image: var(--texture);
  background-size: var(--atlas-width) var(--atlas-height);
  background-position: var(--u) var(--v);
  background-repeat: no-repeat;
  image-rendering: pixelated;
  transform: scale(var(--flip-x), var(--flip-y));
}

.face-front {
  transform: translate(-50%, -50%) translateZ(calc(var(--d) / 2));
}

.face-back {
  transform: translate(-50%, -50%) rotateY(180deg) translateZ(calc(var(--d) / 2));
  filter: brightness(.86);
}

.face-right {
  transform: translate(-50%, -50%) rotateY(-90deg) translateZ(calc(var(--w) / 2));
  filter: brightness(.78);
}

.face-left {
  transform: translate(-50%, -50%) rotateY(90deg) translateZ(calc(var(--w) / 2));
  filter: brightness(.82);
}

.face-top {
  transform: translate(-50%, -50%) rotateX(90deg) translateZ(calc(var(--h) / 2));
  filter: brightness(1.08);
}

.face-bottom {
  transform: translate(-50%, -50%) rotateX(-90deg) translateZ(calc(var(--h) / 2));
  filter: brightness(.7);
}

.pcl-skin-preview__modes {
  position: absolute;
  right: 8px;
  bottom: 8px;
  display: flex;
  overflow: hidden;
  border: 1px solid var(--pcl-c5);
  border-radius: 4px;
  background: var(--pcl-c7);
}

.pcl-skin-preview__modes button {
  width: 34px;
  height: 24px;
  padding: 0;
  border: 0;
  background: transparent;
  color: var(--pcl-muted);
  font: 400 calc(11px * var(--pcl-font-scale, 1))/1 var(--pcl-font);
  cursor: pointer;
}

.pcl-skin-preview__modes button[aria-pressed="true"] {
  background: var(--pcl-c3);
  color: #fff;
}

.pcl-skin-preview__modes button:disabled {
  opacity: .5;
  cursor: default;
}
</style>
