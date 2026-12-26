# Usage: python make_keyboard_icons.py <output folder>  (study, 25/12: our keyboard keys over the button atlas 5b206f1c97633c05-00005e14; the default keys)
# the same cells as make_button_icons.py; a key is a light cap on a dark base, with its name or its sign drawn (Enter, Backspace and Tab as on the keys themselves)
from PIL import Image, ImageDraw, ImageFont
import sys, numpy as np
F='/usr/share/fonts/truetype/dejavu/DejaVuSans-Bold.ttf'; FC='/usr/share/fonts/truetype/dejavu/DejaVuSansCondensed-Bold.ttf'
S=4; K=4; W,H=256*S,128*S   # (drawn 4x larger and brought down: smooth edges)
CEL=[(0,56,18,18),(24,56,18,18),(48,56,18,18),(72,56,18,18),(128,56,21,17),(152,56,21,17),(176,56,21,17),(200,56,21,17),(0,80,42,16),(48,80,42,16)]
big=Image.new('RGBA',(W*K,H*K),(0,0,0,0)); d=ImageDraw.Draw(big); U=S*K
INK=(24,27,33,255)
def cap(x,y,w,h):
    x0,y0,x1,y1=x*U+U*.25,y*U+U*.25,(x+w)*U-U*.25-1,(y+h)*U-U*.25-1
    d.rounded_rectangle((x0,y0,x1,y1),radius=3.4*U,fill=(30,33,39,255))                                   # the base
    d.rounded_rectangle((x0+U*.8,y0+U*.6,x1-U*.8,y1-U*.8),radius=2.8*U,fill=(150,156,168,255))            # the side
    d.rounded_rectangle((x0+U*1.5,y0+U*1.0,x1-U*1.5,y1-U*2.9),radius=2.2*U,fill=(240,242,246,255))        # the top
    return (x0+x1)/2,(y0+U*1.0+y1-U*2.9)/2
def word(x,y,w,h,t,size,f=F):
    cx,cy=cap(x,y,w,h); fo=ImageFont.truetype(f,int(size*U)); b=d.textbbox((0,0),t,font=fo); d.text((cx-(b[0]+b[2])/2,cy-(b[1]+b[3])/2),t,font=fo,fill=INK)
def line(p,k): d.line([(a*U,b*U) for a,b in p],fill=INK,width=int(k*U),joint='curve'); [d.ellipse((a*U-k*U/2,b*U-k*U/2,a*U+k*U/2,b*U+k*U/2),fill=INK) for a,b in (p[0],p[-1])]
def tri(p): d.polygon([(a*U,b*U) for a,b in p],fill=INK)
def enter(x,y):
    cx,cy=cap(x,y,18,18); cx/=U; cy/=U; line([(cx+4.2,cy-3.4),(cx+4.2,cy+1.2),(cx-2.2,cy+1.2)],1.7); tri([(cx-5.2,cy+1.2),(cx-1.6,cy-1.9),(cx-1.6,cy+4.3)])
def tab(x,y): word(x,y,18,18,'Tab',6.6,FC)
def back(x,y):   # the backspace sign: a tag pointing left with a cross in it
    cx,cy=cap(x,y,18,18); cx/=U; cy/=U; P=[(cx-6,cy),(cx-2.5,cy-3.7),(cx+5.4,cy-3.7),(cx+5.4,cy+3.7),(cx-2.5,cy+3.7)]; tri(P)
    q=lambda a,b,c,e: d.line([(a*U,b*U),(c*U,e*U)],fill=(240,242,246,255),width=int(1.15*U)); m=cx+1.4; q(m-1.7,cy-1.7,m+1.7,cy+1.7); q(m-1.7,cy+1.7,m+1.7,cy-1.7)
tab(0,56); enter(24,56); back(48,56); word(72,56,18,18,'F',10.5)          # triangle Tab, cross Enter, circle Backspace, square F
word(128,56,20,16,'Q',9.5); word(152,56,20,16,'Z',9.5); word(176,56,20,16,'E',9.5); word(200,56,20,16,'C',9.5)   # L1 Q, L2 Z, R1 E, R2 C
word(0,80,42,16,'M',9.5); word(48,80,42,16,'Esc',8.5,FC)                 # select M, start Esc
# the D-pad is put together by the game from four arms, each of them dark or lit: small keys, the lit one with its arrow (the arrow keys)
def arm(x,y,dx,dy,lit):
    q=6.35; x0=x+(.1 if dx<0 else 7.75-q if dx>0 else (7.8-q)/2); y0=y+(.1 if dy<0 else 7.95-q if dy>0 else (7.9-q)/2); x1,y1=x0+q,y0+q
    d.rounded_rectangle((x0*U,y0*U,x1*U,y1*U),radius=1.5*U,fill=(30,33,39,255))
    d.rounded_rectangle(((x0+.4)*U,(y0+.3)*U,(x1-.4)*U,(y1-.4)*U),radius=1.2*U,fill=(150,156,168,255) if lit else (74,79,88,255))
    d.rounded_rectangle(((x0+.65)*U,(y0+.45)*U,(x1-.65)*U,(y1-1.1)*U),radius=1.0*U,fill=(240,242,246,255) if lit else (108,114,124,255))
    cx,cy=(x0+x1)/2,(y0+.45+y1-1.1)/2; ink=INK if lit else (62,67,76,255); a,b=1.6,1.45
    P=[(cx+dx*a,cy+dy*a),(cx-dx*1.15+dy*b*1.1,cy-dy*1.15+dx*b*1.1),(cx-dx*1.15-dy*b*1.1,cy-dy*1.15-dx*b*1.1)]; d.polygon([(p*U,q*U) for p,q in P],fill=ink)
for x,y,dx,dy in ((96,56,0,-1),(112,56,0,1),(96,64,1,0),(96,72,-1,0)): arm(x,y,dx,dy,False); arm(x+8,y,dx,dy,True)
hd=big.resize((W,H),Image.BOX); a=np.asarray(hd).copy()
for x,y,w,h in CEL+[(96,56,31,9),(96,64,16,16)]: c=a[y*S:(y+h)*S,x*S:(x+w)*S]; c[c[...,3]==0]=(0,0,0,1)   # cleared cells (alpha 1)
Image.fromarray(a).save(sys.argv[1]+'/5b206f1c97633c05-00005e14.hd.png'); ov=Image.fromarray(a)
b=np.asarray(ov.resize((256,128),Image.BOX)).copy(); m=a[...,3].reshape(128,4,256,4).max(axis=(1,3)); b[...,3]=np.where((b[...,3]==0)&(m>0),1,b[...,3]); Image.fromarray(b).save(sys.argv[1]+'/5b206f1c97633c05-00005e14.1x.png')
