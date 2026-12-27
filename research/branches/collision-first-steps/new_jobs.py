"""New jobs for Automatic: public ones that no bench set uses, and generated ones. Fixed before any result was seen."""
import sys,json,math,random,os
sys.path.append(os.path.dirname(os.path.abspath(__file__)))
HERE=os.path.dirname(os.path.abspath(__file__)); sys.path[:0]=[os.path.dirname(HERE)+"/tools/bench3dm"]; os.makedirs(HERE+"/work",exist_ok=True); os.chdir(HERE+"/work")
import fetch_new
import bench_jobs as b
os.makedirs('new',exist_ok=True); names=[]
def write(n,parts,sheets,gap=0.0,margin=0.0,measure='sheets'):
    for i,p in enumerate(parts): p['id']=i
    json.dump({"schema":"opennest.job/1","name":n,"measure":measure,"units":"units","spacing":gap,"margin":margin,"parts":parts,"sheets":sheets},open(f'new/{n}.json','w')); names.append(n)
L=lambda f:json.load(open(f))
for n in 'blaz1 fu jakobs1 jakobs2'.split():
    p,s,_,_=b.strip(L(f'pub/sp/{n}.json'),None); write('strip_'+n,p,s,measure='length')
    p,s,_,_=b.bins(L(f'pub/sp/{n}.json'),{'bin':2.0 if n=='fu' else 1.8}); write('sq_'+n,p,s)
for n in 'TC013C12 TF014C10 TM016C10 TS018C8'.split():
    p,s,_,_=b.jp2(open(f'pub/es/{n}.txt').read(),None); write('jp_'+n,p,s)
for f,k in (('2024-07-01',1),('2024-07-15',1),('2024-08-25_1',1),('2024-08-25_4',1),('2024-09-11',1),('2025-01-12',1),('2026-02-05_2',1),('2026-04-08_sub_3',1),('2026-10-23',1),('knight_body',1),('2024-07-01',12),('2024-08-25_1',4)):
    d=L(f'pub/ps/{f}.json')
    for i in d['item_types']: i['copies']=i.get('copies',1)*k
    p,s,g,m=b.packingsolver(d,None); write('ps_'+f.replace('-','')+('' if k==1 else f'x{k}'),p,s,g,m)
rect=b.rect
def star(r,rng,n,rough): return [[r*(1+rng.uniform(-rough,rough))*math.cos(2*math.pi*i/n),r*(1+rng.uniform(-rough,rough))*math.sin(2*math.pi*i/n)] for i in range(n)]
def ell(a,c,n=48): return [[a*math.cos(2*math.pi*i/n),c*math.sin(2*math.pi*i/n)] for i in range(n)]
def leaf(a,c,n=20): return [[a*math.cos(math.pi*i/n),c*math.sin(math.pi*i/n)] for i in range(n+1)]+[[a*math.cos(math.pi*i/n),0.35*c*math.sin(math.pi*i/n)] for i in range(n-1,0,-1)]
def shape(kind,rng,S):
    a,c=rng.uniform(.12,.34)*S,rng.uniform(.08,.24)*S; t=rng.uniform(.25,.45)*min(a,c)
    if kind=='L': return [[0,0],[a,0],[a,t],[t,t],[t,c],[0,c]],[]
    if kind=='T': m=rng.uniform(.3,.5)*a; return [[0,0],[a,0],[a,t],[m+t,t],[m+t,c],[m,c],[m,t],[0,t]],[]
    if kind=='U': return [[0,0],[a,0],[a,c],[a-t,c],[a-t,t],[t,t],[t,c],[0,c]],[]
    if kind=='tri': return [[0,0],[a,rng.uniform(0,.3)*c],[rng.uniform(0,1)*a,c]],[]
    if kind=='trap': u=rng.uniform(.1,.4)*a; return [[0,0],[a,0],[a-u,c],[rng.uniform(0,.5)*u,c]],[]
    if kind=='star': return star(.45*c+.2*a,rng,rng.randint(7,12),.28),[]
    if kind=='ell': return ell(a/2,c/2),[]
    if kind=='leaf': return leaf(a/2,c),[]
    if kind=='frame': w=.18*min(a,c); return rect(1.5*a,1.5*c),[[[w,w],[w,1.5*c-w],[1.5*a-w,1.5*c-w],[1.5*a-w,w]]]
    if kind=='small': k=rng.uniform(.25,.4); q,_=shape(rng.choice(['tri','L','trap']),rng,S*k); return q,[]
def gen(n,kinds,need,sheets,rot=0,gap=0.0,margin=0.0,S=1000,most=6,few=False):
    rng=random.Random('automatic '+n); size=abs(b.area(sheets[0]['outer']))-sum(abs(b.area(h)) for h in sheets[0]['holes']); parts=[];a=0
    while a<need*size:
        o,h=shape(rng.choice(kinds),rng,S); o=b.clean(o); p=dict(qty=rng.randint(1,most),rotations=rot if rot!='mix' else rng.choice([0,1,2,4]),outer=o,holes=h); parts.append(p); a+=b.part_area(p)*p['qty']
    write(n,parts,sheets,gap,margin)
sh=lambda o,h=(),k=1:dict(count=k,outer=o,holes=[list(x) for x in h])
P=['L','T','U','tri','trap','star','ell','leaf']; W=rect(1000,700)
Ls=[[0,0],[1000,0],[1000,350],[500,350],[500,800],[0,800]]; hole=[[400,250],[400,450],[620,450],[620,250]]; circle=ell(450,450,64)
gen('g_curved_one',['ell','leaf'],.55,[sh(W,k=3)]); gen('g_curved_many',['ell','leaf'],2.6,[sh(W,k=7)])
gen('g_brackets_one',['L','T','U'],.5,[sh(W,k=3)]); gen('g_brackets_many',['L','T','U'],3.2,[sh(W,k=9)])
gen('g_frames_one',['frame','small'],.35,[sh(W,k=3)]); gen('g_frames_many',['frame','small'],1.5,[sh(W,k=6)])
gen('g_fixed_one',P,.5,[sh(W,k=3)],rot=1); gen('g_fixed_many',P,2.6,[sh(W,k=8)],rot=1); gen('g_limits_many',P,2.1,[sh(W,k=7)],rot='mix'); gen('g_limits_one',P,.55,[sh(W,k=3)],rot='mix')
gen('g_sizes_many',P,3.0,[sh(rect(800,600)),sh(rect(1200,700)),sh(rect(1000,500)),sh(rect(800,600)),sh(rect(1200,700)),sh(rect(1000,500)),sh(rect(1200,700)),sh(rect(1200,700))])
gen('g_sizes2_many',['tri','trap','star'],2.2,[sh(rect(1500,1000)),sh(rect(900,900)),sh(rect(1500,1000)),sh(rect(900,900)),sh(rect(1500,1000))])
gen('g_lsheet_one',P,.5,[sh(Ls,k=3)]); gen('g_lsheet_many',P,2.3,[sh(Ls,k=7)])
gen('g_holesheet_one',P,.5,[sh(W,[hole],3)]); gen('g_holesheet_many',P,2.3,[sh(W,[hole],7)])
gen('g_round_one',P,.5,[sh(circle,k=3)]); gen('g_gap_many',P,1.9,[sh(W,k=7)],gap=6.0,margin=10.0)
gen('g_small_one',['small','tri','star'],.6,[sh(rect(700,500),k=3)],S=700,most=9); gen('g_large_many',['star','trap','L'],4.2,[sh(rect(700,500),k=12)],S=1500,most=3)
for n in names:
    d=json.load(open(f'new/{n}.json')); print(n,sum(p['qty'] for p in d['parts']),'need %.2f'%(sum(b.part_area(p)*p['qty'] for p in d['parts'])/max(abs(b.area(s['outer'])) for s in d['sheets'])),end='; ')
print(len(names))
