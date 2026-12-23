from PIL import Image, ImageDraw, ImageFont
F='/usr/share/fonts/truetype/dejavu/DejaVuSans-Bold.ttf'
cps=list(range(32,127))+list(range(0xA0,0x100))+list(range(0x400,0x460))+[ord(c) for c in '–—‘’“”•…™←↑→↓△□○✕↔↕↻↗↯⇄⇅≈◎◉▼⊕']
out=['typedef struct{int cp,w;const unsigned char*a;}Glyph;',f'#define NGLYPH {len(cps)}']
for n,size in enumerate((24,44)):
    f=ImageFont.truetype(F,size); h=int(size*1.3); tab=[]
    for c in cps:
        w=max(1,round(f.getlength(chr(c)) if hasattr(f,'getlength') else f.getsize(chr(c))[0])); im=Image.new('L',(w,h)); ImageDraw.Draw(im).text((0,0),chr(c),255,f)
        out.append(f'static const unsigned char g{n}_{c}[]={{{",".join(map(str,im.tobytes()))}}};')
        tab.append(f'{{{c},{w},g{n}_{c}}}')
    out.append(f'#define H{n} {h}\nstatic const Glyph font{n}[]={{{",".join(tab)}}};')
open('app/font.h','w').write('\n'.join(out))
im=Image.new('RGB',(512,512),(6,12,28)); d=ImageDraw.Draw(im)
d.ellipse((60,150,452,290),outline=(0,190,255),width=14); d.ellipse((186,50,326,390),outline=(0,110,255),width=14)
t=ImageFont.truetype(F,64); tw,th=d.textsize('GYRO AIM',font=t) if hasattr(d,'textsize') else d.textbbox((0,0),'GYRO AIM',font=t)[2:]; d.text((256-tw//2,450-th//2),'GYRO AIM',(255,255,255),t); im.save('app/icon0.png')
