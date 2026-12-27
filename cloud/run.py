"""out, jobs, seeds, variants, seconds, processes"""
import json,os,subprocess,sys,time
from concurrent.futures import ThreadPoolExecutor
sys.path[:0]=["../tools/bench3dm","../tools/validation"]
import bench
W=""; cores=bench.Cores(); pre=W+"preload_fixed.so"; LIB=os.environ.get("LIB",W+"lib")
out,jobs,seeds,vs,Ts,n=sys.argv[1:7]; done=set()
if os.path.exists(out): done={(r["job"],r["seed"],r["var"],r["T"]) for r in map(json.loads,open(out))}
def one(a):
    j,s,v,T=a
    while not os.environ.get("NOWAIT") and subprocess.run(['pgrep','-f',r'^[^ ]*python[^ ]* .*run_tests\.py'],capture_output=True).stdout: time.sleep(20)   # the release tests come first
    core=cores.take()
    env={"PATH":os.environ["PATH"],**{k:v for k,v in os.environ.items() if k.startswith("X_")},"NP_THREADS":"1","NFP_THREADS":"1","OMP_NUM_THREADS":"1","LD_PRELOAD":pre,"BENCH_CPU_CLOCK":"1","BENCH_NFP_LIB":LIB+"/nfp_nest.so"}
    try: q=subprocess.run([sys.executable,"-B",W+"one.py",LIB,j,str(s),v,str(T),str(core)],env=env,capture_output=True,text=True,timeout=900); t=q.stdout; e=q.stderr[-300:]
    except subprocess.TimeoutExpired: t=""; e="time"
    finally: cores.give_back(core)
    r=[l[4:] for l in t.splitlines() if l.startswith("ROW ")]
    if r:
        with open(out,"a") as f: f.write(r[0]+"\n")
    else: print("FAIL",a,e,flush=True)
todo=[(j,int(s),v,float(T)) for s in seeds.split(",") for T in Ts.split(",") for j in jobs.split(",") for v in vs.split(",") if (os.path.basename(j).replace(".json",""),int(s),v,float(T)) not in done]
with ThreadPoolExecutor(int(n)) as ex: list(ex.map(one,todo))
