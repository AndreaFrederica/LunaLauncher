// SPDX-License-Identifier: MPL-2.0
const $ = (q) => document.querySelector(q),
    { run, listen } = window.link;
const inst = $('#instance'),
    dev = $('#device'),
    modal = $('dialog'),
    input = $('input'),
    area = $('textarea');
let parts = [],
    online = false,
    generation = 0;
const status = (s) => ($('footer').textContent = s);
const message = (e) => e.message.split('Error: ').pop();
function action(fn) {
    return async function () {
        this.disabled = true;
        try {
            await fn();
        } catch (e) {
            status(message(e));
        } finally {
            this.disabled = false;
        }
    };
}
function options(select, ids) {
    const value = select.value;
    select.replaceChildren(...ids.map((s) => new Option(s || '启动器文件（只读）', s)));
    if (ids.includes(value)) select.value = value;
}
function setOnline(v) {
    online = v;
    $('#intro').hidden = v;
    $('main').hidden = !v;
    $('#connect').textContent = v ? '断开' : '连接';
    dev.disabled = $('#scan').hidden = v;
    if (!v) {
        ++generation;
        modal.close();
        area.value = '';
        input.value = '';
        parts = [];
        $('#list').replaceChildren();
        $('nav').replaceChildren();
        options(inst, []);
        $('#game').disabled = true;
        $('#game').textContent = '游戏未运行';
    }
}
async function scan() {
    options(dev, await run('devices'));
    status(dev.value ? '已发现设备，请确认手机端授权' : '没有可用设备，请检查 USB 调试和 ADB');
}
$('#scan').onclick = action(scan);
$('#connect').onclick = action(async () => {
    if (online) return run('disconnect');
    if (!dev.value) throw Error('没有选择设备');
    status('正在验证手机授权…');
    const ids = await run('connect', dev.value);
    options(inst, ['', ...ids]);
    setOnline(true);
    await refresh();
});
$('#neo').onclick = action(() => run('neo'));
$('#game').onclick = action(() => run('game'));
$('#reload').onclick = action(() => refresh());
inst.onchange = action(() => refresh([]));
const path = (name) => [...parts, name].filter(Boolean).join('/');
const file = (op, name, extra = {}) =>
    run('file', op, { instance: inst.value, path: path(name) || '.', ...extra });
function button(parent, label, fn) {
    const el = document.createElement('button');
    el.textContent = label;
    el.onclick = action(fn);
    parent.append(el);
    return el;
}
function edit(title, fn, { name = '', text = '', showName = true, showText = false } = {}) {
    area.readOnly = !inst.value;
    $('#save').hidden = !inst.value;
    $('#cancel').textContent = inst.value ? '取消' : '关闭';
    $('#title').textContent = title;
    $('#error').textContent = '';
    input.value = name;
    input.hidden = !showName;
    area.value = text;
    area.hidden = !showText;
    $('#save').onclick = action(async () => {
        try {
            if (showName && (!input.value || /[\\/:]|[. ]$/.test(input.value))) throw Error('请输入有效名称');
            await fn(input.value, area.value);
            modal.close();
            await refresh();
        } catch (e) {
            $('#error').textContent = message(e);
        }
    });
    modal.showModal();
}
$('#cancel').onclick = () => modal.close();
$('#new').onclick = () =>
    edit('新建 UTF-8 文件', (n, content) => file('write', n, { content }), { showText: true });
$('#mkdir').onclick = () => edit('新建目录', (n) => file('mkdir', n));
async function transfer(cmd, name) {
    const seq = generation;
    status('正在准备传输…');
    const r = await run(cmd, inst.value, path(name));
    if (!online || seq !== generation) return;
    await refresh();
    if (r) status('已校验 ' + r.size + ' B · SHA-256 ' + r.sha256);
}
$('#upload').onclick = action(() => transfer('upload'));
async function openText(name) {
    const seq = generation;
    const { content, revision } = await file('read', name);
    if (seq !== generation) return;
    if (/[\0\ufffd]/.test(content)) throw Error('仅支持编辑 UTF-8 文本，请下载二进制文件');
    edit(
        (inst.value ? '编辑 · ' : '查看 · ') + name,
        (_, value) =>
            file('write', name, {
                revision,
                content: content.includes('\r\n') ? value.replaceAll('\n', '\r\n') : value,
            }),
        { text: content, showText: true, showName: false },
    );
}
async function refresh(dest = parts) {
    const seq = ++generation;
    parts = dest;
    const nav = $('nav'),
        list = $('#list');
    nav.replaceChildren();
    list.replaceChildren();
    for (const id of ['upload', 'new', 'mkdir']) $('#' + id).disabled = !inst.value;

    button(nav, inst.value ? '实例根目录' : '启动器根目录', () => refresh([]));
    parts.forEach((s, i) => {
        nav.append(' / ');
        button(nav, s, () => refresh(parts.slice(0, i + 1)));
    });
    const entries = await file('list');
    if (seq !== generation) return;
    for (const { name, isDir, isLink, size } of entries.sort((a, b) => Number(b.isDir) - Number(a.isDir))) {
        const row = document.createElement('div');
        row.className = 'row';
        list.append(row);
        const label = button(row, (isDir ? '▸　' : '·　') + name, () =>
            isDir ? refresh([...parts, name]) : openText(name),
        );
        label.className = 'name';
        if (isLink) {
            label.disabled = true;
            continue;
        }
        const s = document.createElement('small');
        s.textContent = isDir ? '目录' : size < 1024 ? size + ' B' : (size / 1024).toFixed(1) + ' KiB';
        row.append(s);
        if (!isDir) button(row, '下载', () => transfer('download', name));
        if (!inst.value) continue;
        button(row, '改名', () =>
            edit('重命名', (n) => file('rename', name, { destination: path(n) }), { name }),
        );
        button(row, '删除', () =>
            edit('确认永久删除 ' + name + ' ？', () => file('remove', name, { confirm: true }), {
                showName: false,
            }),
        );
    }
    if (!inst.value) return status(entries.length + ' 项　·　只读，点击文本可预览，选择实例后可编辑');
    status(entries.length + ' 项　·　点击文件编辑 UTF-8 文本　·　请停止游戏后写入');
}
listen((type, value) => {
    if (type === 'offline') {
        setOnline(false);
        status(value);
        return;
    }
    if (!online) return;
    if (type === 'progress') status('传输中 ' + value + '%');
    if (type === 'game') {
        $('#game').disabled = !value;
        $('#game').textContent = value ? '游戏 · ' + value : '游戏未运行';
    }
    if (
        type === 'instances' &&
        JSON.stringify(value) !== JSON.stringify([...inst.options].slice(1).map((o) => o.value))
    ) {
        const old = inst.value;
        options(inst, ['', ...value]);
        if (old !== inst.value) {
            modal.close();
            refresh([]).catch((e) => status(message(e)));
        }
    }
});
scan().catch(() => status('未找到 ADB，请配置 PATH 或 ANDROID_HOME 后重启'));
