"""out jobs seeds iterations mode variants processes"""
import glob,json,os,subprocess,sys
from concurrent.futures import ThreadPoolExecutor
X=os.path.dirname(os.path.abspath(__file__))+'/';out,jobs,seeds,ns,mode,vs,k=sys.argv[1:8]
SETS=dict(dev='swim,shirts,trousers,albano,mao,marques,dagli,shapes1,gardeyn2,gardeyn9,adirondack_chair,table,chair,stool_x10,stepladder,deer_2,knight_armor,three_sheet_sizes,bins_swim,bins_shirts,bins_trousers,bins_mao,hides1,hides5',
 few='few_strips_straight,few_strips_curved,few_cut_0,few_cut_5,few_cut_10,few_cut_10_holes,few_marques',new=','.join(sorted(glob.glob(X+'work/new/*.json'))))
jobs=','.join(SETS.get(j,j) for j in jobs.split('+')).split(',');done=set()
if os.path.exists(X+out):done={(r['job'],r['seed'],r['n'],r['mode'],r['var']) for r in map(json.loads,open(X+out))}
def one(a):
    j,s,n,v=a
    try:q=subprocess.run([sys.executable,'-B',X+'one.py',j,s,n,mode,v],capture_output=True,text=True,timeout=1800);r=[l[4:] for l in q.stdout.splitlines() if l.startswith('ROW ')];e=q.stderr[-300:]
    except subprocess.TimeoutExpired:r=[];e='time'
    if r:open(X+out,'a').write(r[0]+'\n')
    else:print('FAIL',a,e,flush=True)
todo=[(j,s,n,v) for s in seeds.split(',') for n in ns.split(',') for j in jobs for v in vs.split(',') if (os.path.basename(j).replace('.json',''),int(s),int(n),mode,v) not in done]
print(len(todo),'solves',flush=True)
with ThreadPoolExecutor(int(k)) as ex:list(ex.map(one,todo))
print('done')
