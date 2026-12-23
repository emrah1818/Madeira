# SPDX-License-Identifier: GPL-3.0-or-later
"""Host test of the In-Between Theater shop: python3 run-theater-test.py <Base dir> <work dir>"""
import sys,subprocess,os
here=os.path.dirname(os.path.abspath(__file__)); sys.path.insert(0,here); import mbe,mvgl
B,W=sys.argv[1:3]; os.makedirs(W+'/patch/data',exist_ok=True)
L=lambda t,n:(n.split('_',1)[1],)+mbe.load_csv(f'{B}/data/{t}.mbe/{n}.csv')
for t,ns in (('shop',['000_shop_parameter','001_shop_lineup']),('develop',['000_develop_item'])): mbe.write(f'{W}/patch/data/{t}.mbe',[L(t,n) for n in ns])
mbe.write(W+'/item.mbe',[L('item','000_item_parameter')])
rd=lambda p:open(p,'rb').read()
F=[('data\\shop.mbe',rd(W+'/patch/data/shop.mbe')),('data\\develop.mbe',rd(W+'/patch/data/develop.mbe'))]
subprocess.check_call(['gcc','-O2','-w','-o',W+'/ht',here+'/shopmod-hooktest.c'])
o=mbe.read(W+'/patch/data/shop.mbe'); price={r[0]:int(r[9]) for r in mbe.read(W+'/item.mbe')['item_parameter']}; items=set(price)-{'805','806','824','825','826','827'}
for tag,extra,app in (('item in patch',1,0),('item in app_0',0,1),('built-in list',0,0)):
    mvgl.write(W+'/patch.dx11.mvgl',F+([('data\\item.mbe',rd(W+'/item.mbe'))] if extra else []))
    if app: mvgl.write(W+'/app_0.dx11.mvgl',[('data\\item.mbe',rd(W+'/item.mbe'))])
    elif os.path.exists(W+'/app_0.dx11.mvgl'): os.remove(W+'/app_0.dx11.mvgl')
    print('##',tag); print(subprocess.check_output([W+'/ht',W,W+'/res','patch/data/develop.mbe','patch/data/shop.mbe'],text=True))
    n=mbe.read(W+'/res-1'); a,b=o['shop_lineup'],n['shop_lineup']
    assert n['shop_parameter']==o['shop_parameter']
    th=lambda r:91<=int(r[1])<=96
    for x,y in zip(a,b):
        if th(x): assert x[:6]==y[:6] and x[7]==y[7] and y[8]==''
        elif x[1]=='1000': assert x[:8]==y[:8] and y[8]==''
        else: assert x==y
    for g in range(91,97):
        s=[r[3] for r in b if r[1]==str(g)]; assert set(s)==items and len(s)==len(items),(g,len(s),len(items))
        assert all(r[5]=='-1' and r[7]=='-1' and r[8]=='' and (int(r[6])==max(1,(price[r[3]]+50)//100) if price[r[3]]>0 else int(r[6])>=5) for r in b if r[1]==str(g))
    assert len({r[0] for r in b})==len(b)
    if tag=='item in patch': print({k:next(r[6] for r in b if r[1]=='96' and r[3]==k) for k in ('1','15','59','60','91','901','10001','22101')},{k:price[k] for k in ('1','15','59','60','91','901')})
    print('OK',len(a),'->',len(b),'rows;',len(items),'items in each theater shop')
