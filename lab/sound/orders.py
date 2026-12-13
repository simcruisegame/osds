# Order levels at steady holds (render-engine ... steady): per hold, level and the first orders relative to the firing order.
import numpy as np,wave,sys
f=sys.argv[1]; events=int(sys.argv[2])
w=wave.open(f);x=np.frombuffer(w.readframes(w.getnframes()),np.int16)/32000.;r=w.getframerate()
idle=float(sys.argv[3]) if len(sys.argv)>3 else 850
holds=[("idle",idle,0)]+[(f'{rp}{"on" if k==0 else "off"}',rp,1+i*2+k) for i,rp in enumerate([1500,3000,4500,6000]) for k in (0,1)]
for name,rpm,h in holds:
  seg=x[int((h+0.4)*r):int((h+0.95)*r)]
  win=np.hanning(len(seg)); sp=np.abs(np.fft.rfft(seg*win)); fr=np.fft.rfftfreq(len(seg),1/r)
  def lev(fhz):
    i=np.argmin(np.abs(fr-fhz)); return 20*np.log10(sp[max(i-2,0):i+3].max()+1e-12)
  fire=rpm/60*events/2
  orders=[0.5,1,1.5,2,2.5,3,4,5,6,8,10]
  base=lev(fire)
  bands=[(0,200),(200,500),(500,1000),(1000,2000),(2000,4000),(4000,8000),(8000,16000)]
  P=sp**2; tot=P.sum()
  bandtxt=' '.join(f'{int(10*np.log10(P[(fr>=a)&(fr<b)].sum()/tot+1e-12)):>3}' for a,b in bands)
  rms=20*np.log10(np.sqrt(np.mean(seg**2))+1e-9)
  print(f'{name:>8} rms {rms:6.1f}  bands[0-.2,-.5,-1,-2,-4,-8,-16k] {bandtxt}  orders(x fire) '+' '.join(f'{o}:{lev(fire*o/ (events/2) * (events/2))-base:+.0f}' for o in []), end='')
  print(' crank orders '+' '.join(f'{o}:{lev(rpm/60*o)-base:+.0f}' for o in orders))
