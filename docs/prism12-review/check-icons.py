"""Verify reviewed Classic icon sets independently of the host line endings."""
from pathlib import Path
import csv
import subprocess
import xml.etree.ElementTree as ET

HERE = Path(__file__).resolve().parent

def tree(ref):
    files = subprocess.check_output(['git', 'ls-tree', '-r', ref, 'launcher/resources'], text=True)
    return {p: meta.split()[2] for meta, p in (line.split('\t') for line in files.splitlines())}


def inspect():
    old, new = tree('cb2a6215d'), tree('9119acc19')
    with (HERE/'files.csv').open(encoding='utf-8-sig') as stream:
        rows = [r for r in csv.DictReader(stream) if r['路径'].startswith('launcher/resources/')]
    paths = [row['路径'] for row in rows if Path(row['路径']).is_file()]
    hashes = subprocess.check_output(['git','hash-object','--stdin-paths'], input='\n'.join(paths)+'\n',text=True)
    current = dict(zip(paths,hashes.splitlines(),strict=True))
    refs, evidence = {}, {}
    for path in paths:
        qrc = Path(path)
        if qrc.suffix != '.qrc':
            continue
        root = ET.parse(qrc)
        urls = set()
        for group in root.findall('qresource'):
            for item in group.findall('file'):
                f = qrc.parent/item.text
                url = ':'+group.get('prefix').rstrip('/')+'/'+item.get('alias',item.text)
                if url in urls or not f.is_file():
                    raise ValueError((path,url,f))
                refs[f.as_posix()] = url
                urls.add(url)
        evidence[path] = f'check-icons.py 检查 {len(urls)} 条资源引用，路径唯一且文件均存在。'
    for row in rows:
        p = row['路径']
        if p in evidence:
            continue
        target = old if row['决策']=='保留' else new
        if current.get(p)!=target.get(p):
            raise ValueError(('blob mismatch',p))
        if p not in current:
            if p in refs or p not in old:
                raise ValueError(('unexpected removal',p))
            evidence[p]='check-icons.py 已随 9119acc19 移除，Qt 清单未引用。'
            continue
        if p.endswith('.svg') and not ET.parse(p).getroot().tag.endswith('svg'):
            raise ValueError(p)
        if p.endswith('.png'):
            from PIL import Image
            with Image.open(p) as image:
                image.verify()
        ref = 'cb2a6215d' if target is old else '9119acc19'
        evidence[p]=f'check-icons.py 与 {ref} 的 Git 对象 {current[p][:12]} 一致，'+refs.get(p,'未注册至 QRC')+'。'
    print(len(evidence),'reviewed,',len(refs),'references,',len(set(current)-set(refs)),'unregistered including manifests')
    return evidence

if __name__=='__main__':
    inspect()
