"""Compute non-reproducing, aggregate tempo/onset and RMS diagnostics of local user files.
No audio is returned or retained. Pulse estimates can be half/double-time; not song IDs."""
import json, subprocess, sys, pathlib
import numpy as np
from scipy import signal
RATE=8000
WINDOW=30
HOP=128
NFFT=1024
def summarize(file):
    p=subprocess.Popen(['ffmpeg','-nostdin','-v','error','-i',str(file),'-vn','-ac','1','-ar',str(RATE),'-f','f32le','-'],stdout=subprocess.PIPE)
    pulses=[]; rms=[]; seconds=0; windows=0
    while True:
        b=p.stdout.read(RATE*WINDOW*4)
        if not b: break
        x=np.frombuffer(b,dtype='<f4');seconds+=len(x)/RATE
        if len(x)<RATE*15:continue
        windows+=1
        rms.append(float(20*np.log10(max(np.sqrt(np.mean(x*x)),1e-8))))
        frames=np.lib.stride_tricks.sliding_window_view(x,NFFT)[::HOP]
        spec=np.log1p(10*np.abs(np.fft.rfft(frames*np.hanning(NFFT),axis=1)))
        flux=np.maximum(np.diff(spec,axis=0),0).mean(axis=1)
        flux=flux-np.mean(flux)
        ac=signal.correlate(flux,flux,mode='full',method='fft')[len(flux)-1:]
        if ac[0]<=0:continue
        lo=int(60*RATE/HOP/155);hi=int(60*RATE/HOP/65)
        cand=signal.find_peaks(ac[lo:hi+1])[0]+lo
        if len(cand)==0:continue
        ix=int(cand[np.argmax(ac[cand])])
        if ac[ix]/ac[0] < .10:continue
        y0,y1,y2=ac[ix-1:ix+2]
        delta=.5*(y0-y2)/(y0-2*y1+y2) if y0-2*y1+y2 else 0
        pulses.append(float(60*RATE/HOP/(ix+np.clip(delta,-.5,.5))))
    if p.wait()!=0:raise RuntimeError('decode failed')
    def qt(values): return [round(float(v),1) for v in np.percentile(values,[25,50,75])] if values else []
    return dict(duration=round(seconds),windows=windows,pulse_candidates=len(pulses),pulse_bpm_quartiles=qt(pulses),rms_db_quartiles=qt(rms))
if __name__=='__main__':
    for f in sys.argv[1:]:
        print(json.dumps({'file':pathlib.Path(f).name,**summarize(f)}),flush=True)
