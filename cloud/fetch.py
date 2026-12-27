import json,os,urllib.request,sys
def get(repo,commit,path,to):
    if os.path.exists(to): return
    os.makedirs(os.path.dirname(to),exist_ok=True)
    try: open(to,'wb').write(urllib.request.urlopen(f"https://raw.githubusercontent.com/{repo}/{commit}/{path}",timeout=60).read())
    except Exception as e: print(path,e)
t=json.load(open('ps.json'))
for x in t['tree']:
    p=x['path']
    if p.startswith('data/irregular/users/') and p.endswith('.json') and 'solution' not in p and x['size']<130000: get('fontanf/packingsolver','837b4018f3f90af3064007b506d7ffc0ef23a907',p,'pub/ps/'+p.split('/')[-1])
get('fontanf/packingsolver','837b4018f3f90af3064007b506d7ffc0ef23a907','data/irregular/opencutlist/knight_body.json','pub/ps/knight_body.json')
for n in 'blaz1 fu jakobs1 jakobs2'.split(): get('JeroenGar/sparrow','07f8bf53dc4d517f2b7c18a07047365e80a2c0d9',f'data/input/{n}.json',f'pub/sp/{n}.json')
for n in 'TB012C10 TC013C12 TF014C10 TL015C15 TM016C10 TX017C12 TS018C8 TO019C15'.split(): get('ESICUP/datasets','154a8f006a8e72f65d734f2d1e36777f678f31f8',f'2d_irregular/terashima2/{n}.txt',f'pub/es/{n}.txt')
