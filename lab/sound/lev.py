import numpy as np,wave,sys
segs=[(0.3,1.4,'idle'),(3,3.5,'2600on'),(6,6.5,'4900on'),(8.5,9,'5100off'),(10.5,11,'2900on')]
for f in sys.argv[1:]:
  w=wave.open(f);x=np.frombuffer(w.readframes(w.getnframes()),np.int16)/32000;r=w.getframerate()
  print(f.split('/')[-1],' '.join(f'{n}:{20*np.log10(np.sqrt(np.mean(x[int(a*r):int(b*r)]**2))+1e-9):.1f}' for a,b,n in segs), 'peak %.2f'%np.abs(x).max())
