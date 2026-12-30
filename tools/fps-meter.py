# Reads (never writes) the co-op step rate from the running game (Steam build only). Logs each second to fps.log, prints stalls.
import ctypes as C, time, subprocess, struct
k=C.WinDLL('kernel32',use_last_error=True); k.OpenProcess.restype=C.c_void_p
G=0x0142EBA0
def pid():
    o=subprocess.run(['tasklist','/fi','imagename eq conviction_game.exe','/fo','csv','/nh'],capture_output=True,text=True).stdout
    return int(o.split('","')[1]) if 'conviction_game' in o.lower() else 0
def rd(h,a,n):
    b=C.create_string_buffer(n); g=C.c_size_t()
    return b.raw if k.ReadProcessMemory(C.c_void_p(h),C.c_void_p(a),b,C.c_size_t(n),C.byref(g)) else None
say=lambda *a: print(time.strftime('%H:%M:%S'),*a,flush=True)
h=p=0; run=False; last=None; seen=0; low=[]; stall=-99; LOG='fps.log'
while True:
    q=pid()
    if q!=p:
        if h: k.CloseHandle(C.c_void_p(h))
        p=q; h=k.OpenProcess(0x1010,False,p) if p else 0; run=False; last=None
    for _ in range(5):
        time.sleep(1)
        if not h: break
        b=rd(h,G,4); s=struct.unpack('<I',b)[0] if b else 0
        d=rd(h,s+0x70,0x24) if s else None
        if not d or struct.unpack_from('<I',d,0xC)[0]!=3:
            if run: say('METER co-op stopped'); run=False
            last=None; continue
        n=struct.unpack_from('<I',d,0)[0]; hz=struct.unpack_from('<f',d,0x20)[0]; t=time.perf_counter()
        if not run: say(f'METER co-op running, game aims for {hz:.0f} steps/s'); run=True; seen=0; low=[]
        if last:
            low.append(((n-last[0])/(t-last[1]),hz))
            open(LOG,'a').write(f'{time.strftime("%H:%M:%S")} {low[-1][0]:.0f} {hz:.0f}\n')
            if low[-1][0]<15 and t-stall>20: say(f'STALL {low[-1][0]:.0f} fps'); stall=t
        last=(n,t)
        if len(low)>600: low=[]
