"""Read-only Git audit. Run from repository root. Does not approve any file."""
import csv, re, subprocess, pathlib, collections, struct, xml.etree.ElementTree as ET
out=pathlib.Path(__file__).parent
base='9a9e8573aaac3b7b49d79aa0d0544b7913e4d84f'
luna='cb2a6215d62027ba9146b7a8e1a5704df9359d3a'
up='9e44e925e7c8b16e2935de3e6878483afef8b032'
rel='9119acc1953716e4434e34e22bcb9f4a8d8d15e4'
common='194b72f180f82f8d6596b7ca310d4d47afbe1341'
def git(*args):return subprocess.check_output(['git','-c','core.quotePath=false',*args]).decode('utf8','replace')
def changes(a,b):
    d={}
    for chunk in git('diff','--no-ext-diff','--no-renames','-U0',a,b).split('diff --git a/')[1:]:
        name,body=chunk.split('\n',1); p=name.split(' b/')[0]; d[p]=body
    return d
u,c,l,r=changes(base,up),changes(common,up),changes(base,luna),changes(up,rel)
rows=list(csv.reader((out/'files.csv').open(encoding='utf-8-sig')))[1:]
assert len(rows)==len(set(u)|set(c)|set(r)) and {x[0] for x in rows}==set(u)|set(c)|set(r)
def tree(rev):return dict(line.split('\t')[::-1] for line in git('ls-tree','-r',rev).splitlines())
lt,ut,bt=map(tree,[luna,up,base]);proc=subprocess.Popen(['git','cat-file','--batch'],stdin=subprocess.PIPE,stdout=subprocess.PIPE)
def read(t,p):
    if p not in t or ' blob ' not in t[p]:return b''
    proc.stdin.write((t[p].split()[-1]+'\n').encode());proc.stdin.flush();size=int(proc.stdout.readline().split()[-1]);data=proc.stdout.read(size);proc.stdout.read(1);return data
def describe(t,p):
    if p not in t:return '-'
    if ' commit ' in t[p]:return t[p]
    if p.endswith(('.png','.svg','.qrc','.ui','.theme')):
        b=read(t,p)
        if p.endswith('.png'):return 'PNG %dx%d'%struct.unpack('>II',b[16:24])
        if p.endswith('.theme'):return ';'.join(x for x in b.decode().splitlines() if '=' in x)
        try:root=ET.fromstring(b)
        except ET.ParseError as e:return str(e)
        if p.endswith('.svg'):return 'SVG '+str(root.get('viewBox') or (root.get('width'),root.get('height')))+' nodes='+str(len(list(root.iter())))
        if p.endswith('.ui'):return str(len(root.findall('.//widget')))+' widgets; '+str(len(root.findall('.//connection')))+' connections'
        files=[str(pathlib.PurePosixPath(p).parent/f.text) for f in root.iter('file')];return str(len(files))+' files; missing: '+','.join(x for x in files if x not in t)
    return ''
refs=collections.defaultdict(set)
for p in lt:
    if not p.startswith(('launcher/','tests/','neo-ui/src/')) or not p.endswith(('.cpp','.h','.hpp','.ts','.vue','meson.build')):continue
    for token in set(re.findall(rb'\b[A-Za-z_]\w{3,}\b',read(lt,p))):refs[token.decode()].add(p)
pattern=re.compile(r'\b(?:emit\w*|Q_EMIT|connect|disconnect|signals|slots|Q_SIGNALS|Q_SLOTS|Q_OBJECT|abort|canAbort|deleteLater|invokeMethod|begin\w+Rows|end\w+Rows|beginResetModel|endResetModel|setProgress|setStatus|setDetails|setTransferRate|propagateStepProgress|\w+Changed|\w+Finished|finished|succeeded|failed|destroyed|singleShot|startTask|executeTask)\b')
def inspect(diff):
    lines=[s for s in diff.splitlines() if s.startswith(('+','-')) and not s.startswith(('+++','---'))]; hits=[s[:240] for s in lines if pattern.search(s)]
    return [sum(s.startswith('+') for s in lines),sum(s.startswith('-') for s in lines),len(hits),' | '.join(hits)]
with (out/'evidence.csv').open('w',encoding='utf-8-sig',newline='') as f:
    w=csv.writer(f);w.writerow(['path','base','Luna blob','12 blob','Luna asset','12 asset','Luna changed consumers (lexical)','up +','up -','up event lines','up event evidence','Luna +','Luna -','Luna event lines','Luna event evidence','maintenance +','maintenance -','maintenance event lines','maintenance event evidence'])
    for row in rows:
        p=row[0]; key=pathlib.PurePosixPath(p).stem; consumers=sorted((refs[key]&l.keys())-{p})
        w.writerow([p,'11.0.2' if p in u else '11.0.0',lt.get(p,''),ut.get(p,''),describe(lt,p),describe(ut,p),';'.join(consumers),*inspect(u.get(p,c.get(p,''))),*inspect(l.get(p,'')),*inspect(r.get(p,''))])
proc.stdin.close();proc.wait()
