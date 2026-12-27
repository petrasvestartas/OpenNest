"""One solve through on_nest_solve: lib folder, job, seed, variant O C K A, seconds of processor time."""
import ctypes as C, json, os, sys, time
sys.path[:0]=["../tools/bench3dm","../tools/validation"]
import bench, bench_jobs, gh_solvers
lib,name,seed,var,T,core=sys.argv[1:7]; seed=int(seed); T=float(T); os.sched_setaffinity(0,{int(core)})
I,D=C.c_int,C.c_double
class O(C.Structure):
    _fields_=[(n,I) for n in "struct_size solver rotations order use_holes tidy exact_fit seed generations placement mutation population all_rotations rounds starts poles compact fit threads mirror layout_search restarts".split()]+[("seconds",D),("spacing",D),("margin",D),("attempts",I),("sheet_order",I),("time_limit",D),("fewer_sheets",I),("reserved",I)]
class M(C.Structure): _fields_=[("struct_size",I),("code",I),("number",I),("count",I),("text",C.c_char_p)]
if name.startswith("{"): spec=json.loads(name)
if name.endswith(".json"): doc=json.load(open(name)); name=os.path.basename(name)[:-5]
else: inst,=bench_jobs.select(name); doc=bench_jobs.build("bench_data",inst)
if var in "CD": os.environ["X_COL"]=str(T)
core_lib=C.CDLL(lib+"/nfp_nest.so"); opt=doc.get("options",{})
j=gh_solvers.Job(core_lib,doc,opt.get("order",0)); o=O(struct_size=C.sizeof(O)); s={"O":0,"C":1,"K":2,"A":3,"E":2,"D":1}[var]
core_lib.on_nest_options_default(s,C.byref(o)); o.rotations=opt.get("rotations",0); o.seed=seed; o.threads=1; o.order=opt.get("order",0)
if var=="O": o.attempts=10**6; o.time_limit=T
if var in "KE": o.seconds=T
if var in "ED": o.exact_fit=0
if var in "ACD": o.time_limit=T
c=time.process_time(); core_lib.on_nest_solve.argtypes=[C.c_void_p,C.c_void_p]; j.need(core_lib.on_nest_solve(j.h,C.byref(o))); c=time.process_time()-c
m=M(struct_size=C.sizeof(M)); core_lib.on_nest_message.argtypes=[C.c_void_p,I,C.c_void_p]; core_lib.on_nest_message(j.h,0,C.byref(m)); msg=m.text.decode() if var=="A" and m.text else ""
p=j.result(); r=bench.measure(doc,p); print("ROW "+json.dumps(dict(job=name,seed=seed,var=var,T=T,cpu=round(c,2),msg=msg,**r)))
