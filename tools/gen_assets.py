from PIL import Image, ImageDraw, ImageFont
import os
D='/usr/share/fonts/truetype/dejavu/DejaVuSans-Bold.ttf'
H=os.path.dirname(os.path.abspath(__file__))+'/fonts/'
SB,BD=H+'Inter-SemiBold.otf',H+'Inter-Bold.otf'
F=D
cps=list(range(32,127))+list(range(0xA0,0x100))+list(range(0x400,0x460))+[ord(c) for c in '–—‘’“”•…™←↑→↓△□○✕↔↕↻↗↯⇄⇅≈◎◉▼⊕']
SYMBOLS=set(map(ord,'←↑→↓△□○✕↔↕↻↗↯⇄⇅≈◎◉▼⊕')) # not in Inter
def fonts(path,prefix,sizes):
    out=['typedef struct{int cp,w;const unsigned char*a;}Glyph;',f'#define NGLYPH {len(cps)}']
    for n,(size,face) in enumerate(sizes):
        main,sym=ImageFont.truetype(face,size),ImageFont.truetype(D,size); h=int(size*1.3); tab=[]
        up,down=main.getmetrics(); base=(h-up-down)//2+up
        for c in cps:
            f=sym if c in SYMBOLS else main
            # CI runs Ubuntu 20.04 with Pillow 7: no getlength() or anchor= there
            adv=f.getlength(chr(c)) if hasattr(f,"getlength") else f.getsize(chr(c)*2)[0]-f.getsize(chr(c))[0]
            w=max(1,round(adv)); im=Image.new('L',(w,h)); ImageDraw.Draw(im).text((0,base-f.getmetrics()[0]),chr(c),255,f)
            out.append(f'static const unsigned char g{prefix}{n}_{c}[]={{{",".join(map(str,im.tobytes()))}}};')
            tab.append(f'{{{c},{w},g{prefix}{n}_{c}}}')
        out.append(f'#define {prefix.upper()}H{n} {h}\nstatic const Glyph {prefix}font{n}[]={{{",".join(tab)}}};')
    open(path,'w').write('\n'.join(out))
fonts('app/font.h','',[(24,SB),(44,BD)])
fonts('app/menu_font.h','m',[(16,SB),(20,SB),(24,SB)])
im=Image.new('RGB',(512,512),(6,12,28)); d=ImageDraw.Draw(im)
d.ellipse((60,150,452,290),outline=(0,190,255),width=14); d.ellipse((186,50,326,390),outline=(0,110,255),width=14)
t=ImageFont.truetype(F,64); tw,th=d.textsize('GYRO AIM',font=t) if hasattr(d,'textsize') else d.textbbox((0,0),'GYRO AIM',font=t)[2:]; d.text((256-tw//2,450-th//2),'GYRO AIM',(255,255,255),t); im.save('app/icon0.png')
