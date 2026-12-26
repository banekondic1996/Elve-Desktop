import socket,struct,os,sys,time,threading,subprocess,tempfile
kind=sys.argv[1]  # ext|kde
T=tempfile.mkdtemp(); os.environ['XDG_RUNTIME_DIR']=T
up=os.path.join(T,'up'); srv=socket.socket(socket.AF_UNIX); srv.bind(up); srv.listen(1)
R='proj/ElveShell/Taskbar/native/bin/elve-wl-relay'
pr=subprocess.Popen([R,'--listen','rl','--upstream','up','--ctl','rl.ctl','--exit-when-idle','--title','*','--debug'],stderr=subprocess.PIPE,env=os.environ)
time.sleep(.5)
def msg(i,op,body=b''): return struct.pack('<II',i,((8+len(body))<<16)|op)+body
def s(x): b=x.encode()+b'\0'; b+=b'\0'*((-len(b))%4); return struct.pack('<I',len(x)+1)+b
log=[]
def server():
  try:
    server2()
  except Exception as e:
    import traceback; traceback.print_exc()
def server2():
    c,_=srv.accept(); c.settimeout(0.3)
    try:
        if c.recv(1,socket.MSG_PEEK)==b'': c.close(); c,_=srv.accept()
    except socket.timeout: pass
    c.settimeout(None); print("ACCEPTED",flush=True); buf=b""
    while True:
        try: d=c.recv(65536)
        except Exception as e: print("RECVERR",e,flush=True); break
        if not d: print("EOF",flush=True); break
        buf+=d
        while len(buf)>=8:
            i,sz=struct.unpack('<II',buf[:8]); op=sz&0xffff; sz>>=16
            if len(buf)<sz: break
            body=buf[8:sz]; buf=buf[sz:]
            log.append((i,op,body)); print("SRV",i,op,len(body),flush=True)
            if i==1 and op==1:   # get_registry -> globals
                rid=struct.unpack('<I',body)[0]
                gl=[(1,'wl_compositor',4),(2,'xdg_wm_base',1)]
                gl.append((3,'ext_background_effect_manager_v1',1) if kind=='ext' else (3,'org_kde_kwin_blur_manager',1))
                for n,name,v in gl: c.send(msg(rid,0,struct.pack('<I',n)+s(name)+struct.pack('<I',v)))
            if i==1 and op==0:   # sync -> done + delete_id
                cb=struct.unpack('<I',body)[0]; c.send(msg(cb,0,struct.pack('<I',0))+msg(1,1,struct.pack('<I',cb)))
cl=socket.socket(socket.AF_UNIX); cl.connect(os.path.join(T,'rl'))
th=threading.Thread(target=server,daemon=True); th.start()
def bind(rid,name,iface,v,nid): return msg(rid,0,struct.pack('<I',name)+s(iface)+struct.pack('<II',v,nid))
cl.send(msg(1,1,struct.pack('<I',2)))
time.sleep(.2)
cl.send(bind(2,1,'wl_compositor',4,3)+bind(2,2,'xdg_wm_base',1,4))
cl.send(msg(3,0,struct.pack('<I',5))+msg(4,2,struct.pack('<II',6,5))+msg(6,1,struct.pack('<I',7))+msg(7,2,s('Top')))
cl.send(msg(5,1,struct.pack('<Iii',8,0,0))+msg(5,6))
def ctl0(c):
    x=socket.socket(socket.AF_UNIX); x.connect(os.path.join(T,'rl.ctl')); x.send((c+'\n').encode()); r=x.recv(300).decode().strip(); x.close(); return r
ctl0('region 0,0,50,50')
for k in range(9,14):
    cl.send(msg(1,0,struct.pack('<I',k))); time.sleep(.1)
cl.send(msg(5,1,struct.pack('<Iii',8,0,0))+msg(5,6))
time.sleep(.3)
def ctl(c):
    x=socket.socket(socket.AF_UNIX); x.connect(os.path.join(T,'rl.ctl')); x.send((c+'\n').encode()); r=x.recv(300).decode().strip(); x.close(); return r
print(ctl('status'))
print(ctl('region 0,0,100,40'))
print(ctl('status'))
log.clear(); print(ctl('blur on')); time.sleep(.3)
print(ctl('status'))
names={}
for i,op,b in log: print(i,op,b[:48].hex() if i!=2 else b)
log.clear(); print(ctl('region 0,0,300,80;10,100,50,50')); time.sleep(.3)
print('--- after region change')
for i,op,b in log: print(i,op,b.hex())
log.clear(); print(ctl('blur off')); time.sleep(.3)
print('--- blur off')
for i,op,b in log: print(i,op,b.hex())
pr.terminate(); print(pr.stderr.read().decode()[-2500:]); print([ (i,op) for i,op,b in log][:5])
