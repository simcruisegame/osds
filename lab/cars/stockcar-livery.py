# Stock car liveries: the flat blue of the body map becomes a colour, a stripe and a number. Own plain designs, no real team's.
import sys
from PIL import Image, ImageDraw, ImageFont, ImageChops
D=sys.argv[1]; base=Image.open(D+'/temp1_c.png').convert('RGB')
r,g,b=base.split()
near=lambda ch,v:ch.point(lambda x:255 if abs(x-v)<=12 else 0)
mask=ImageChops.multiply(ImageChops.multiply(near(r,24),near(g,60)),near(b,140))
N=[7,12,23,31,44,58,66,88,9,17,71]
C=[('#b81414','#f2f2f2'),('#f2f2f2','#163f9e'),('#e8b50c','#141414'),('#0f6b2a','#f0d000'),('#e4e4e4','#c21a1a'),('#151515','#e05a00'),
   ('#e2580a','#101010'),('#6f7378','#e9e32a'),('#5b1a78','#f2f2f2'),('#0b8794','#f2f2f2'),('#c9a06a','#3a1c0c')]
F='C:/Windows/Fonts/ariblk.ttf'
k=2048/1932
def num(n,h,col,edge):
    f=ImageFont.truetype(F,int(h)); w=f.getbbox(str(n),stroke_width=12); im=Image.new('RGBA',(w[2]-w[0]+8,w[3]-w[1]+8))
    ImageDraw.Draw(im).text((4-w[0],4-w[1]),str(n),font=f,fill=col,stroke_width=12,stroke_fill=edge); return im
for i,(n,(a,s)) in enumerate(zip(N,C)):
    im=Image.new('RGB',base.size,a); d=ImageDraw.Draw(im)
    box=lambda x0,y0,x1,y1:d.rectangle([x0*k,y0*k,x1*k,y1*k],fill=s)
    if i%3==0: box(0,900,1932,1032)                                   # one wide centre stripe
    elif i%3==1: box(0,860,1932,925); box(0,1007,1932,1072)           # twin stripes
    else: box(0,540,520,1400); box(0,0,230,520); box(0,1440,230,1932) # nose block
    box(0,20,1932,75); box(0,1870,1932,1932)                          # sills
    ink,edge=(s,a) if i%3==2 else (s,'#101010' if sum(int(s[j:j+2],16) for j in(1,3,5))>380 else '#f4f4f4')
    t=num(n,250*k,ink,edge)
    def put(q,x,y): im.paste(q,(int(x*k-q.width/2),int(y*k-q.height/2)),q)
    put(t,905,1735); put(t.rotate(180),905,205)
    roof=num(n,300*k,ink if i%3==2 else a,edge if i%3==2 else s); put(roof,1060,966)
    out=base.copy(); out.paste(im,(0,0),mask); out.quantize(64,dither=0).save(f'{D}/temp1_c-livery{i}.png',optimize=True)
W=Image.new('RGB',(1536,1024))
for i in range(11): W.paste(Image.open(f'{D}/temp1_c-livery{i}.png').convert('RGB').resize((380,340)),(i%4*384,i//4*342))
W.save(sys.argv[2])
