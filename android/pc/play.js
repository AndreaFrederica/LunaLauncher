// SPDX-License-Identifier: MPL-2.0
import { pcmBlocks } from './pcm.mjs';
const sound = document.querySelector('#sound');
const context = new AudioContext({ latencyHint: 'interactive' });
const volume = context.createGain();
volume.connect(context.destination);
let nextTime = 0;
function soundLabel() {
    sound.textContent = context.state !== 'running' ? '开启声音' : volume.gain.value ? '静音' : '取消静音';
}
sound.onclick = async () => {
    if (context.state !== 'running') await context.resume();
    else volume.gain.value = volume.gain.value ? 0 : 1;
    soundLabel();
};
context.onstatechange = soundLabel;
function audioStream() {
    return pcmBlocks((left, right) => {
        if (context.state !== 'running' || nextTime > context.currentTime + 0.16) return;
        const buffer = context.createBuffer(2, left.length, 48000);
        buffer.copyToChannel(left, 0);
        buffer.copyToChannel(right, 1);
        const source = context.createBufferSource();
        source.buffer = buffer;
        source.connect(volume);
        if (nextTime < context.currentTime + 0.003) nextTime = context.currentTime + 0.055;
        source.start(nextTime);
        nextTime += buffer.duration;
        soundLabel();
    });
}
let pushAudio = audioStream();
const img = document.querySelector('img'),
    label = document.querySelector('span');
let resolution = '',
    grabbed = false,
    dx = 0,
    dy = 0,
    url,
    count = 0,
    moving = false;
const held = new Set();
const codes = {
    Space: 32,
    Quote: 39,
    Comma: 44,
    Minus: 45,
    Period: 46,
    Slash: 47,
    Semicolon: 59,
    Equal: 61,
    BracketLeft: 91,
    Backslash: 92,
    BracketRight: 93,
    Backquote: 96,
    Escape: 256,
    Enter: 257,
    Tab: 258,
    Backspace: 259,
    Insert: 260,
    Delete: 261,
    ArrowRight: 262,
    ArrowLeft: 263,
    ArrowDown: 264,
    ArrowUp: 265,
    PageUp: 266,
    PageDown: 267,
    Home: 268,
    End: 269,
    ShiftLeft: 340,
    ControlLeft: 341,
    AltLeft: 342,
    ShiftRight: 344,
    ControlRight: 345,
    AltRight: 346,
};
for (let i = 0; i < 26; i++) codes['Key' + String.fromCharCode(65 + i)] = 65 + i;
for (let i = 0; i < 10; i++) codes['Digit' + i] = 48 + i;
for (let i = 1; i <= 12; i++) codes['F' + i] = 289 + i;
function send(type, args, ms = 100) {
    return window.link
        .run('action', { type, ...args, ms })
        .catch(() => (label.textContent = '请让游戏保持在手机前台'));
}
function release() {
    held.clear();
    dx = dy = 0;
    document.exitPointerLock();
}
window.link.listen((type, data) => {
    if (type === 'audio') return pushAudio(data);
    if (type === 'audio-wait') {
        pushAudio = audioStream();
        sound.textContent = '等待声音';
        return;
    }
    if (type === 'state') {
        if (grabbed && !data.grabbed) release();
        grabbed = data.grabbed;
    }
    if (type === 'wait') {
        release();
        label.textContent = '等待手机游戏画面…';
    }
    if (type === 'frame') {
        if (url) URL.revokeObjectURL(url);
        url = URL.createObjectURL(new Blob([data], { type: 'image/jpeg' }));
        img.src = url;
        img.hidden = false;
    }
});
img.onload = () => {
    resolution = img.naturalWidth + ' × ' + img.naturalHeight;
    count++;
};
setInterval(() => {
    if (count) label.textContent = resolution + '　' + count + ' FPS';
    count = 0;
}, 1000);
function press(key) {
    if (!key || held.size >= 16 || held.has(key)) return;
    held.add(key);
    send('keys', { keys: [key] }, 150);
}
setInterval(() => {
    if (held.size) send('keys', { keys: [...held] }, 150);
}, 100);
window.onblur = release;
document.onpointerlockchange = () => {
    if (!document.pointerLockElement) held.clear();
};
window.onkeydown = (e) => {
    if (e.code === 'F8') {
        release();
        return;
    }
    if (codes[e.code]) {
        e.preventDefault();
        if (!e.repeat) press(codes[e.code]);
    }
};
window.onkeyup = (e) => held.delete(codes[e.code]);
document.oncontextmenu = (e) => e.preventDefault();
const buttons = [-1, -3, -2];
window.onmouseup = (e) => held.delete(buttons[e.button]);
img.onmousedown = (e) => {
    if (grabbed) {
        if (document.pointerLockElement) press(buttons[e.button]);
        else img.requestPointerLock();
        return;
    }
    const r = img.getBoundingClientRect(),
        [width, height] = resolution.split(' × ').map(Number),
        scale = Math.min(r.width / width, r.height / height);
    const x = 0.5 + (e.clientX - r.left - r.width / 2) / (scale * width);
    const y = 0.5 + (e.clientY - r.top - r.height / 2) / (scale * height);
    if (x >= 0 && x <= 1 && y >= 0 && y <= 1) send('click', { x, y });
};
img.onmousemove = (e) => {
    if (grabbed && document.pointerLockElement) {
        dx += e.movementX;
        dy += e.movementY;
    }
};
setInterval(async () => {
    if (moving || (!dx && !dy)) return;
    moving = true;
    const clamp = (v) => Math.max(-4096, Math.min(4096, Math.round(v)));
    const delta = { x: clamp(dx), y: clamp(dy) };
    dx = dy = 0;
    await send('look', delta, 1);
    moving = false;
}, 33);
document.querySelector('#full').onclick = () =>
    document.fullscreenElement ? document.exitFullscreen() : document.documentElement.requestFullscreen();
