"""One Collision solve. job seed iterations mode variant: mode E = engine with finish, W = whole on_nest_solve; variant base or S/F + step [* factor], e.g. F0.02*0.8 (the caller asks for fewer) or F0.02@0.8 (the engine takes fewer, its preview below 500 is decided before)"""
import ctypes as C,json,os,sys,time
job,seed,n,mode,var=sys.argv[1:6];seed=int(seed);n=int(n)
rounds=n
if var not in('base','rule'):
    step,_,f=var[1:].partition('@')
    if f:os.environ['X_FACTOR']=f
    else:step,_,f=var[1:].partition('*');rounds=max(1,round(n*float(f or 1)))
    os.environ['NP_EXPL_STEP0']=step
    if var[0]=='F':os.environ['X_COLD']='1'
os.environ.update(NP_THREADS='1',NFP_THREADS='1',OMP_NUM_THREADS='1')
HERE=os.path.dirname(os.path.abspath(__file__));ROOT=os.path.dirname(HERE);sys.path[:0]=[ROOT+'/tools/bench3dm',ROOT+'/tools/validation']
import bench,bench_jobs,gh_solvers as g
L=os.environ['XLIB_RULE'] if var=='rule' else os.environ.get('XLIB',HERE+'/work/lib')   # rule: another build
if job.endswith('.json'):doc=json.load(open(job));name=os.path.basename(job)[:-5]
else:
    i,=bench_jobs.select(job);assert i['set'] in('dev','few','slow'),i['set'];doc=bench_jobs.build(HERE+'/work/data',i);name=job
info={}
if mode=='E':
    c=time.process_time();p,info=g.solve(dict(nfp=L+'/nfp_nest.so',physics=L+'/nest_physics.so'),doc,'collision',seed,work=rounds,settings=dict(n_threads=1));c=time.process_time()-c
else:
    I,D=C.c_int,C.c_double
    class O(C.Structure):
        _fields_=[(k,I) for k in "struct_size solver rotations order use_holes tidy exact_fit seed generations placement mutation population all_rotations rounds starts poles compact fit threads mirror layout_search restarts".split()]+[("seconds",D),("spacing",D),("margin",D),("attempts",I),("sheet_order",I),("time_limit",D),("fewer_sheets",I),("reserved",I)]
    core=C.CDLL(L+'/nfp_nest.so');j=g.Job(core,doc);o=O(struct_size=C.sizeof(O));core.on_nest_options_default(1,C.byref(o))
    o.seed=seed;o.threads=1;o.rounds=rounds;core.on_nest_solve.argtypes=[C.c_void_p,C.c_void_p]
    c=time.process_time();j.need(core.on_nest_solve(j.h,C.byref(o)));c=time.process_time()-c;p=j.result()
r=bench.measure(doc,p)
print('ROW '+json.dumps(dict(job=name,seed=seed,n=n,mode=mode,var=var,cpu=round(c,2),fit_cpu=info.get('exact_fit_cpu',0),rounds=info.get('rounds'),valid=r['valid'],filled=r['filled'],sheets=r['sheets'],left=r['parts']-r['placed'],hash=bench.fingerprint(p))))
