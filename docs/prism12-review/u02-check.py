"""Verify both U02 batches and generate visual indexes from the original PNGs."""
import json
from PIL import Image, ImageDraw
from u02 import OUT, REPORT, SOURCES, diff, sha


def main():
    stress, standard = [json.loads(p.read_text()) for p in (REPORT, REPORT.with_name('u02-standard.json'))]
    for label in SOURCES:
        a,b = [report['installs'][label] for report in (stress,standard)]
        assert a['before']==a['after']==a['copy']==b['before']==b['after']==b['copy']
    rows = [(100,standard,'100'),(150,stress,'100'),(200,standard,'200'),(225,stress,'150'),(300,stress,'200')]
    icon_sheet = Image.new('RGB',(960,5*144),'#eeeeee')
    draw = ImageDraw.Draw(icon_sheet)
    results = {}
    for i,(percent,report,key) in enumerate(rows):
        root = OUT/'standard' if report is standard else OUT
        new,old = [root/label/key for label in ('new','old')]
        runs = report['runs'][key]
        for label,folder in [('new',new),('old',old)]:
            assert all(run['exit']==0 for run in runs[label]['smoke'].values())
            for name,entry in runs[label]['shots'].items():
                assert sha(folder/name)==entry['sha256']
                assert abs(entry['size'][0]-850*percent/100)<=0.5
        changes = {name:diff(new/name,old/name)['changed'] for name in runs['new']['shots']}
        results[percent] = dict(changedRGB=changes, size=runs['new']['shots']['OSX.png']['size'])
        for j,icon in enumerate(['pe_colored','OSX','iOS']):
            with Image.open(new/(icon+'.png')) as im:
                cut = im.crop(tuple(round(v*percent/100) for v in (15,66,153,134)))
                cut.thumbnail((310,114))
                icon_sheet.paste(cut,(j*320+4,i*144+22))
                draw.text((j*320+4,i*144+4),f'{percent}%  {icon}',fill='black')
    icon_sheet.save(OUT/'icons.png')
    sheet = Image.new('RGB',(1440,940),'#eeeeee')
    draw = ImageDraw.Draw(sheet)
    for i,name in enumerate(['theme-preview','native-complete-package','OSX','iOS']):
        with Image.open(OUT/'new/200'/f'{name}.png') as im:
            im.thumbnail((714,440))
            x,y=i%2*720,i//2*470
            sheet.paste(im,(x,y+22))
            draw.text((x+5,y+3),name,fill='black')
    sheet.save(OUT/'stress-sheet.png')
    for label in SOURCES:
        with Image.open(OUT/'standard'/label/'100/native-complete-package.png') as im:
            for box in [(72,101,280,137),(12,457,200,473)]:
                print(label,box,im.convert('RGB').crop(box).getextrema())
    print(json.dumps(results,indent=2))

if __name__ == '__main__':
    main()
