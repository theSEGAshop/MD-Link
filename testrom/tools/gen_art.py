#!/usr/bin/env python3
"""gen_art.py - MD-Link Adapter Test: draws every screen's fixed part and writes src/art.c / src/art.h (tiles, maps,
palettes, sprites, font). Needs Pillow. The design: TSS Studios, 27 Dec 2026 (oscilloscope)."""
import os,sys,math
from PIL import Image,ImageDraw
HERE=os.path.dirname(os.path.abspath(__file__)); OUT=os.path.join(HERE,'..','src')
W=[int(x,16) for l in open(os.path.join(HERE,'font8.txt')) if not l.startswith('#') for x in l.split()]
def q(c): return tuple(min(238,int(round(v/34))*34) for v in c)
OK=(68,238,102); BAD=(238,68,34); DIM=(68,170,68); LITE=(136,238,136); WHITE=(238,)*3; YEL=(238,204,68); CYA=(68,204,238)
PAL=[[(0,0,0),(0,34,0),(0,68,0),(0,102,34),DIM,(34,170,68),OK,LITE,(204,238,204),(34,204,68),(0,170,34),(68,204,102),WHITE,BAD,(238,170,34),(0,0,0)],
     [(0,0,0),(68,68,102),(204,204,238),(34,102,238),(0,170,238),(136,68,238),(238,34,136),(238,34,34),(136,170,170),(204,136,0),(0,0,34),(0,170,102),WHITE,(0,0,68),(204,238,204),(0,102,34)],
     [(0,0,0),(0,34,0),(0,68,0),YEL,CYA,OK,WHITE,BAD,(68,68,68),(136,136,136),(34,34,34),(0,102,34),(0,0,0),(0,0,0),(0,0,0),(0,0,0)]]
class S:
    def __init__(s): s.im=Image.new('RGB',(320,224),(0,0,0)); s.d=ImageDraw.Draw(s.im); s.d.fontmode='1'
    def t(s,x,y,txt,c=WHITE,sh=(0,0,0)):
        P=s.im.load()
        for i,ch in enumerate(txt):
            for r in range(8):
                w=W[(ord(ch)-32)*8+r]
                for k in range(8):
                    n=(w>>(28-4*k))&15
                    if n and 0<=x+i*8+k<320: P[x+i*8+k,y+r]=q(c if n==12 else sh)
    def ct(s,y,txt,**k): s.t((320-len(txt)*8)//2,y,txt,**k)
def grid(s,y0=0,y1=224):
    for x in range(0,320,16): s.d.line([x,y0,x,y1-1],fill=q((0,34,0)))
    for y in range(y0,y1,16): s.d.line([0,y,319,y],fill=q((0,34,0)))
def letters(H=44,T=11):
    def M(d,x): w=40; d.rectangle([x,0,x+T-1,H-1],fill=1); d.rectangle([x+w-T,0,x+w-1,H-1],fill=1); d.polygon([(x,0),(x+T,0),(x+w//2,H*0.45),(x+w-T-1,0),(x+w-1,0),(x+w-1,6),(x+w//2,H*0.78),(x,6)],fill=1); return w
    def D(d,x): w=34; d.polygon([(x,0),(x+w-10,0),(x+w-1,9),(x+w-1,H-10),(x+w-10,H-1),(x,H-1)],fill=1); d.polygon([(x+T,T-2),(x+w-T-4,T-2),(x+w-T-1,T+2),(x+w-T-1,H-T-2),(x+w-T-4,H-T+1),(x+T,H-T+1)],fill=0); return w
    def L(d,x): w=28; d.rectangle([x,0,x+T-1,H-1],fill=1); d.rectangle([x,H-T+1,x+w-1,H-1],fill=1); return w
    def I(d,x): d.rectangle([x,0,x+T-1,H-1],fill=1); return T
    def N(d,x): w=36; d.rectangle([x,0,x+T-1,H-1],fill=1); d.rectangle([x+w-T,0,x+w-1,H-1],fill=1); d.polygon([(x,0),(x+T,0),(x+w-1,H-12),(x+w-1,H-1),(x+w-T-1,H-1),(x,12)],fill=1); return w
    def K(d,x): w=35; d.rectangle([x,0,x+T-1,H-1],fill=1); d.polygon([(x+T-1,H//2-6),(x+w-14,0),(x+w-1,0),(x+T+9,H//2),(x+w-1,H-1),(x+w-14,H-1),(x+T-1,H//2+6)],fill=1); return w
    im=Image.new('1',(300,H)); d=ImageDraw.Draw(im); x=0; dash=0
    for f in (M,D,None,L,I,N,K):
        if f is None: dash=x; x+=32; continue
        x+=f(d,x)+6
    return im.crop((0,0,x-6,H)),dash
def logo(s,x0,y0):
    ramp=[(204,238,204),LITE,OK,(34,204,68),(0,170,34)]; im,dash=letters(); w,h=im.size; px=im.load(); on=set()
    for y in range(h):
        for x in range(w):
            if px[x,y]: on.add((x+int((h-1-y)*.25),y))
    P=s.im.load()
    for x,y in on:
        for a in (-1,0,1):
            for b in (-1,0,1): P[x0+x+a,y0+y+b]=q((0,68,0))
    for x,y in on: P[x0+x,y0+y]=q(ramp[y*5//h])
    a=x0+dash+h//8-1; y=y0+h//2; d=s.d; L=(a-2,a+16); R=(a+11,a+30)       # the dash: two chain links
    for l,r in (L,R): d.rounded_rectangle([l-1,y-10,r+1,y+9],8,outline=q((0,68,0)),width=6)
    for l,r in (L,R): d.rounded_rectangle([l,y-9,r,y+8],7,outline=q(WHITE),width=4)
    d.rectangle([L[1]-4,y+2,L[1]+1,y+4],fill=q((0,68,0))); d.rectangle([L[1]-3,y-1,L[1],y+4],fill=q(WHITE))
def head(s,foot,back=True):
    d=s.d; d.rectangle([0,0,319,21],fill=0); d.line([0,21,319,21],fill=q(OK)); s.t(8,7,"MD"); d.line([26,10,31,10],fill=q(OK),width=2); s.t(34,7,"LINK"); s.t(216,7,"ADAPTER TEST",c=DIM)
    d.rectangle([0,202,319,223],fill=0); d.line([0,202,319,202],fill=q((0,102,34)))
    if isinstance(foot,str): s.t(8,209,foot,c=DIM); s.t(264,209,"B BACK",c=DIM)
    else:
        for k,l in enumerate(foot): s.t(8,205+k*9,l,c=DIM)
def scr(title,foot):
    s=S(); grid(s); head(s,foot); d=s.d; d.rectangle([12,30,307,194],fill=0,outline=q(OK)); d.rectangle([16,34,303,45],fill=q((0,68,0))); s.t((320-len(title)*8)//2,36,title,c=(204,238,204)); return s
def console(s,x,y):
    d=s.d; g,e=(68,68,68),(136,136,136); d.polygon([(x+5,y),(x+53,y),(x+58,y+18),(x,y+18)],fill=q(g),outline=q(e)); d.rectangle([x,y+18,x+58,y+25],fill=q((34,34,34)),outline=q(e))
    d.ellipse([x+17,y+3,x+41,y+15],outline=q(e)); d.rectangle([x+23,y+7,x+35,y+10],fill=0); d.rectangle([x+7,y+21,x+8,y+21],fill=q(BAD)); d.rectangle([x+39,y+21,x+45,y+23],fill=0); d.rectangle([x+48,y+21,x+54,y+23],fill=0)
WC={1:(34,102,238),2:(0,170,238),3:(136,68,238),4:(238,34,136),5:(238,34,34),6:(136,170,170),7:(204,136,0),8:(0,0,34),9:(0,170,102)}
LB={1:"D0",2:"D1",3:"D2",4:"D3",5:"+5V",6:"unused",7:"TH",8:"GND",9:"TR"}; INK=(0,0,68)
def holes(x,y): P={5-i:(x+18+26*i,y+14) for i in range(5)}; P.update({9-i:(x+31+26*i,y+36) for i in range(4)}); return P
def labpos(n,x,y):
    X,Y=holes(x,y)[n]; return (X-10 if n==6 else X-len(LB[n])*4+1, y-11 if n<6 else y+54)
def plug(s,x,y):
    """view (b) of the wiring diagram (wiring/npl_adapter_wiring.svg): the end of the lead, looking INTO the holes"""
    d=s.d; w,h=140,50; d.polygon([(x,y),(x+w,y),(x+w-13,y+h),(x+13,y+h)],fill=q((68,68,102))); d.polygon([(x+3,y+2),(x+w-3,y+2),(x+w-15,y+h-2),(x+15,y+h-2)],fill=q((204,204,238)))
    for n,(X,Y) in holes(x,y).items():
        d.ellipse([X-9,Y-9,X+9,Y+9],fill=q(WC[n])); d.ellipse([X-7,Y-7,X+7,Y+7],fill=q((0,0,34))); s.t(X-3,Y-3,str(n),sh=(0,0,34))
        if n in (5,8):
            for a in range(0,360,40): d.arc([X-11,Y-11,X+11,Y+11],a,a+22,fill=q((238,34,34) if n==5 else (0,0,34)))
        tx,ty=labpos(n,x,y); s.t(tx,ty,LB[n],c=(238,34,34) if n==5 else INK,sh=WHITE)
SIG=(("D0",OK),("D1",OK),("D2",OK),("D3",OK),("TR",YEL),("TH",CYA))
MENU=["LINE TEST","LINK TEST","STRESS TEST","OSCILLOSCOPE","LAST REPORT"]
PLA=(25,60); PLB=(90,86)      # where the plug is on the LINE TEST screens / on the diagram
ROWS=(("D0",1,1,2),("D1",2,2,3),("D2",3,3,4),("D3",4,4,5),("TR",9,5,6),("TH",7,6,7))
def title():
    s=S(); grid(s); logo(s,36,18); s.ct(74,"LINK ADAPTER TEST SOFTWARE",c=LITE); d=s.d
    for n,(nm,c) in enumerate(SIG): s.t(8,103+16*n,nm,c=c)
    d.rectangle([88,104,239,183],fill=0); d.rectangle([92,107,235,180],fill=0,outline=q(OK))
    for i,m in enumerate(MENU): s.t(120,115+i*12,m,c=(68,204,102))
    d.rectangle([0,202,319,223],fill=0); s.t(8,209,"V"+VERSION,c=DIM); s.t(176,209,"TSS STUDIOS  2026",c=DIM); return s
def line():
    s=scr("LINE TEST","UP/DOWN ONE WIRE   A DIAGRAM"); s.d.rectangle([16,48,175,127],fill=q(WHITE)); plug(s,*PLA); s.t(184,109,"looking INTO",c=DIM); s.t(184,118,"the holes",c=DIM)
    for i,(n,p,h,g) in enumerate(ROWS):
        y=130+i*11; s.d.rectangle([18,y,22,y+6],fill=q(WC[p])); s.t(27,y,n); s.t(48,y,str(p),c=DIM); s.t(64,y,"HV%d"%h,c=DIM); s.t(96,y,"LV%d"%h,c=DIM); s.t(128,y,"GP%d"%g,c=DIM)
    return s
def diagram():
    s=S(); grid(s); head(s,"A RESULTS"); d=s.d; d.rectangle([8,24,311,199],fill=q(WHITE)); d.rectangle([8,24,311,26],fill=q((0,0,34)))
    for k,l in enumerate(("(b) End of your extension lead that","plugs into the console","(female holes),","looking INTO the holes")): s.t(16,32+k*10,l,c=INK,sh=WHITE)
    plug(s,*PLB); d.rounded_rectangle([12,153,307,196],3,fill=q((204,238,204)),outline=q((0,102,34)))
    for k,l in enumerate(("+5 V = TOP-LEFT |","GND = bottom, 2nd from LEFT","pin 1 = top-RIGHT.","Use THIS view for your lead")): s.t((321-len(l)*8)//2,157+k*9,l,c=(0,102,34),sh=(204,238,204))
    return s
def one():
    s=scr("LINE TEST: ONE WIRE","UP/DOWN WIRE   START AGAIN"); s.d.rectangle([16,48,175,127],fill=q(WHITE)); plug(s,*PLA); s.t(184,109,"looking INTO",c=DIM); s.t(184,118,"the holes",c=DIM)
    s.t(64,170,"NEW",c=DIM); s.t(232,170,"OLD",c=DIM); s.ct(182,"BEND THE LEAD: A TICK = CONTACT"); return s
def link():
    s=scr("LINK TEST","LEFT/RIGHT HOST OR JOIN"); console(s,30,54); console(s,231,54); s.t(26,84,"THIS ONE",c=DIM); s.t(218,84,"THE OTHER",c=DIM)
    for i,(a,b) in enumerate((("SENT","RECEIVED"),("WRONG","BAD FRAMES"),("RECONNECTS","BYTES/S"))): s.t(24,118+i*14,a,c=DIM); s.t(168,118+i*14,b,c=DIM)
    s.t(24,164,"LINES",c=DIM)
    for i,(n,c) in enumerate(SIG): s.t(80+i*36,164,n)
    return s
def stress():
    s=scr("STRESS TEST","L/R HOST OR JOIN   START AGAIN"); s.t(24,52,"STAGE",c=DIM); s.t(152,52,"WORK",c=DIM); s.t(192,52,"SILENCE",c=DIM); s.t(256,52,"DROPS",c=DIM)
    s.d.rectangle([24,166,295,174],outline=q((34,170,68))); return s
def report():
    s=scr("LAST REPORT","LEFT/RIGHT DROP LOG")
    for i,a in enumerate(("RAN FOR","DROPS","LONGEST SILENCE","LINE NOISE","BAD CHECKSUMS","LOST OR WRONG","BUSIEST")):
        y=82+i*14; s.t(28,y,a,c=DIM); s.d.line([28+len(a)*8+4,y+6,170,y+6],fill=q((0,68,0)))
    return s
def droplog(): return scr("DROPS, IN ORDER","LEFT/RIGHT REPORT")
def scope():
    s=S(); head(s,("UP/DN VIEW   LEFT/RIGHT SPEED","A FREEZE C TRIG START HOST/JOIN B BACK")); d=s.d
    for x in range(32,304,16): d.line([x,28,x,171],fill=q((0,68,0) if (x-32)%64==0 else (0,34,0)))
    for y in range(28,173,24): d.line([32,y,303,y],fill=q((0,34,0)))
    for n,(nm,c) in enumerate(SIG): s.t(8,36+24*n,nm,c=c)
    return s
# ---- to tiles
bad=[0]
def conv(im,name,allow=None):
    P=im.load(); w,h=im.size; idx=[{q(c):i for i,c in reversed(list(enumerate(p)))} for p in PAL]; tiles=[]; seen={}; mp=[]
    for ty in range(h//8):
        for tx in range(w//8):
            cs={P[tx*8+a,ty*8+b] for a in range(8) for b in range(8)}; best=None
            for k,ix in enumerate(idx):
                miss=[c for c in cs if c not in ix]
                if not miss: best=k; break
            if best is None:
                miss=min((len([c for c in cs if c not in ix]),k) for k,ix in enumerate(idx)); best=miss[1]; bad[0]+=1; print('  %s tile %d,%d: no palette has %s'%(name,tx,ty,cs-set(idx[best])))
            ix=idx[best]; near=lambda c: ix[c] if c in ix else min(range(1,16),key=lambda i:sum((a-b)**2 for a,b in zip(c,q(PAL[best][i]))))
            t=tuple(sum(near(P[tx*8+a,ty*8+b])<<(28-4*a) for a in range(8)) for b in range(8))
            if t not in seen: seen[t]=len(tiles); tiles.append(t)
            mp.append(best<<13|seen[t])
    return tiles,mp
def md(c): c=q(c); return (c[2]//34*2)<<8|(c[1]//34*2)<<4|(c[0]//34*2)
def main():
    global VERSION
    VERSION=[l.split('"')[1] for l in open(os.path.join(OUT,'version.h')) if 'MLT_VERSION' in l][0]
    c=['/* made by tools/gen_art.py: do not edit */','#include "art.h"']; h=['/* made by tools/gen_art.py: do not edit */','#ifndef ART_H','#define ART_H','#include <genesis.h>','typedef struct { const u32 *tiles; u16 n; const u16 *map; } screen_art_t;']
    names=['title','line','diagram','one','link','stress','report','droplog','scope']; tot=0; mx=0
    for n in names:
        s=globals()[n](); s.im.save(os.path.join(HERE,'..','out_'+n+'.png')) if '--png' in sys.argv else None
        t,m=conv(s.im,n); tot+=len(t); mx=max(mx,len(t))
        c.append('static const u32 %s_t[] = {\n%s};'%(n,'\n'.join(' '.join('0x%08X,'%w for w in x) for x in t))); c.append('static const u16 %s_m[] = {%s};'%(n,','.join(map(str,m))))
        c.append('const screen_art_t art_%s = { %s_t, %d, %s_m };'%(n,n,len(t),n)); h.append('extern const screen_art_t art_%s;'%n)
    c.append('const u16 art_pal[48] = {%s};'%','.join('0x%03X'%md(x) for p in PAL for x in p)); h.append('extern const u16 art_pal[48];')
    c.append('const u32 art_font[768] = {%s};'%','.join('0x%08X'%x for x in W)); h.append('extern const u32 art_font[768];')
    # sprites (tiles go down the columns): the red box and the green box round a hole (24x24), six name tags (24x16)
    def spr(im,k):
        ix={q(x):i for i,x in reversed(list(enumerate(PAL[k])))}; P=im.load(); r=[]
        for tx in range(im.width//8):
            for ty in range(im.height//8):
                for b in range(8): r.append(sum((ix[P[tx*8+a,ty*8+b]] if P[tx*8+a,ty*8+b]!=(255,0,255) else 0)<<(28-4*a) for a in range(8)))
        return r
    st=[]
    for col,k in (((238,34,34),1),(OK,0)):
        im=Image.new('RGB',(24,24),(255,0,255)); d=ImageDraw.Draw(im); d.rectangle([0,0,23,23],outline=q(col)); d.rectangle([1,1,22,22],outline=q(col)); st+=spr(im,k)
    for n in ("D0","D1","D2","D3","TR","TH"):
        z=S(); z.im=Image.new('RGB',(24,16),(255,0,255)); z.d=ImageDraw.Draw(z.im); z.d.rectangle([0,0,18,10],fill=q((238,34,34))); z.t(2,2,n,sh=(238,34,34)); st+=spr(z.im,1)
    c.append('const u32 art_spr[%d] = {%s};'%(len(st),','.join('0x%08X'%x for x in st))); h.append('extern const u32 art_spr[];\n#define ART_SPR_TILES %d'%(len(st)//8))
    for nm,(x,y) in (('a',PLA),('b',PLB)):
        H=holes(x,y); pins=(1,2,3,4,9,7); c.append('const s16 art_hole_%s[6][4] = {%s};'%(nm,','.join('{%d,%d,%d,%d}'%(H[p][0]-11,H[p][1]-11,labpos(p,x,y)[0]-2,labpos(p,x,y)[1]-2) for p in pins))); h.append('extern const s16 art_hole_%s[6][4];   /* the box and the name tag: x, y, x, y */'%nm)
    h.append('#endif'); open(os.path.join(OUT,'art.c'),'w').write('\n'.join(c)+'\n'); open(os.path.join(OUT,'art.h'),'w').write('\n'.join(h)+'\n')
    print('tiles in all',tot,'most on a screen',mx,'tiles with a colour missing',bad[0])
if __name__=='__main__': main()
