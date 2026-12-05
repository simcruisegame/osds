# Run it in the folder that holds render-engine.exe: python fit.py <spec.txt> <reference.json> <trials> name=low:high ...
# Random search of a few voice parameters against a reference's idle order levels (median |dB| error).
import json,subprocess,random,sys,numpy as np,wave
base=dict(l.split(None,1) for l in open(sys.argv[1]).read().strip().splitlines())
ref=json.load(open(sys.argv[2])); rpm=ref['rpm']; events=int(ref['cylinders']); mic=ref['mic']
space={k:tuple(map(float,v.split(':'))) for k,v in (a.split('=') for a in sys.argv[4:])}
def score(spec):
  open('fit.txt','w').write('\n'.join(f'{k} {v}' for k,v in spec.items()))
  subprocess.run(['./render-engine.exe','fit.txt','fit','steady',str(rpm)],check=True)
  w=wave.open('fit-outside.wav' if mic=='exterior' else 'fit-cabin.wav');x=np.frombuffer(w.readframes(w.getnframes()),np.int16)/32000.;r=w.getframerate()
  seg=x[int(0.3*r):int(0.95*r)];sp=np.abs(np.fft.rfft(seg*np.hanning(len(seg))));fr=np.fft.rfftfreq(len(seg),1/r)
  def lev(f):
    i=np.argmin(np.abs(fr-f));return 20*np.log10(sp[max(i-2,0):i+3].max()+1e-12)
  fire=rpm/60*ref['firing_order']; b=lev(fire)
  mine=[max(lev(rpm/60*o)-b,-45) for o in ref['orders']]
  return float(np.median(np.abs(np.array(mine)-np.array(ref['order_db'])))),mine
best=(score(base)[0],dict(base)); print('base',best[0])
random.seed(1)
for t in range(int(sys.argv[3])):
  s=dict(best[1])
  for k,(a,b) in space.items():
    if random.random()<0.6: s[k]=f'{random.uniform(a,b):.3g}'
  e,_=score(s)
  if e<best[0]: best=(e,s); print(t,round(e,2),{k:s[k] for k in space})
e,m=score(best[1]); print('best',e,' '.join(f'{o}:{v:+.0f}' for o,v in zip(ref['orders'],m)))
open(sys.argv[1].replace('.txt','-fit.txt'),'w').write('\n'.join(f'{k} {v}' for k,v in best[1].items()))
