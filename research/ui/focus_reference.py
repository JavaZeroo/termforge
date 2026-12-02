from pathlib import Path
import os
if os.environ.get('GITHUB_ACTIONS')!='true' or os.environ.get('RUNNER_ENVIRONMENT')!='github-hosted': raise SystemExit('requires disposable hosted Windows')
import json,time,sys,threading
root=Path.cwd()
sys.path.insert(0,str(root))
from research.ui import r1_vt_fixture as vt, r1_launch as host
import frida,msvcrt
d=root/'local/r28-cursor-keys'
d.mkdir(parents=True,exist_ok=True)
lock=(d/'original.lock').open('a+b')
lock.seek(0)
try:msvcrt.locking(lock.fileno(),msvcrt.LK_NBLCK,1)
except OSError:sys.exit('Original reference already running')
# Preserve the existing Telnet decoder and reply only on a group delimiter.
src=(root/'research/ui/r1_vt_fixture.py').read_text(encoding='utf8')
src=src.replace('content = payload(self.state["columns"])', 'content = bytes.fromhex("1b5b333b3148") + b"TF_MOUSE_READY" + bytes.fromhex("1b5b31323b3148")')
src=src.replace('                self.state["received_hex"] = received.hex()', '''                completed=received.count(124)
                if completed != self.state.get("completed",0):
                    if completed==1: connection.sendall(bytes.fromhex("1b5b3f31303032681b5b3f31303036681b5b333b3148") + b"TF_MOUSE_TRACK" + bytes.fromhex("1b5b31323b3148"))
                    self.state["completed"]=completed
                self.state["received_hex"] = received.hex()''')
env={};exec(src,env);vt.Peer=env['Peer']
def drive(command,out,job,timeout):
    import re
    source=(out/'probe.js').read_text(encoding='utf8')
    original=(root/'research/ui/qt_r1_text.js').read_text(encoding='utf8')
    driver=original[original.index('// Scenario driver'):original.index('        else if(stage===3)')]
    driver=driver.replace('sample(\'initial\');','').replace('__SCENARIO_TIMEOUT_MS__','40000')
    driver+="""
        else if(stage>=3 && stage<=7){
            scan();
            if(!editor || !engine)return;
            const mainH=ptr(winId(main).toString()), helper=ptr('__HELPER__');
            const fg=fn(user,'GetForegroundWindow','pointer',[])();
            const state=fn(gui,'?applicationState@QGuiApplication@@SA?AW4ApplicationState@Qt@@XZ','int',[])();
            if(!fg.equals(mainH)||state!==4){
                if(stage!==3)throw Error('lost device foreground');
                if(!globalThis.focusDue)globalThis.focusDue=Date.now()+4000;
                if(Date.now()>focusDue)throw Error('foreground unavailable');
                fn(user,'SetForegroundWindow','int',['pointer'])(mainH);
                if(fg.equals(helper))fn(user,'PostMessageW','int',['pointer','uint32','pointer','pointer'])(helper,0x8001,mainH,ptr(0));
                due=Date.now()+100;return;
            }
            const marker=stage===3?'TF_MOUSE_READY':'TF_MOUSE_TRACK';
            const r=JSON.parse(evalText('JSON.stringify((function(){var t=window.activeText;if(!t||t.lineText(2).indexOf("'+marker+'")!==0)return null;var s=t.lineStart(2),a=t.visibleRectFromPosition(s),b=t.visibleRectFromPosition(s+4);return {x:a.x,y:a.y,w:(b.x-a.x)/4,h:a.height};})())'));
            if(!r)return;
            if(r.w<=0||r.h<=0)throw Error('bad cell geometry');
            const screen=(col)=>{const local=Memory.alloc(8),pt=Memory.alloc(8);local.writeS32(r.x+(col-1)*r.w+Math.floor(r.w/2));local.add(4).writeS32(r.y+Math.floor(r.h/2));mapGlobal(viewPort(),pt,local);return pt;};
            const pressed=()=>!!(fn(user,'GetAsyncKeyState','int16',['int'])(1)&0x8000);
            const verify=(pt)=>{const top=fn(user,'WindowFromPoint','pointer',['int64'])(pt.readS64());
                if(top.isNull()||!fn(user,'GetAncestor','pointer',['pointer','uint32'])(top,2).equals(mainH))throw Error('mouse point is not owned by this target');};
            const move=(pt)=>{verify(pt);if(!fn(user,'SetCursorPos','bool',['int','int'])(pt.readS32(),pt.add(4).readS32()))throw Error('pointer move failed');};
            const position=(pt)=>{const cur=Memory.alloc(8); if(!fn(user,'GetCursorPos','bool',['pointer'])(cur)||cur.readS64().compare(pt.readS64())!==0)throw Error('wrong mouse position');};
            const sendButton=(pt,flags)=>{verify(pt);position(pt);const input=Memory.alloc(40); input.writeByteArray(new Uint8Array(40));input.add(20).writeU32(flags);
                if(fn(user,'SendInput','uint32',['uint32','pointer','int'])(1,input,40)!==1)throw Error('SendInput failed');};
            if(!globalThis.mouseStates)globalThis.mouseStates=[];
            mouseStates.push({stage,foreground:true,applicationState:state,leftDown:pressed()});
            if(stage===3){if(pressed())throw Error('button already down');focus(editor,7);move(screen(7));key(editor,124,0,'|');}
            if(stage===4){if(pressed())throw Error('button already down');sendButton(screen(7),2);}
            if(stage===5){if(!pressed())throw Error('press missing');move(screen(10));}
            if(stage===6){if(!pressed())throw Error('pointer moved with button released');sendButton(screen(10),4);}
            if(stage===7){if(pressed())throw Error('button remained down');position(screen(10));key(editor,124,0,'|');}
        } else if(stage===8){if((peerState()||{}).completed!==2)return;finished=true;send({kind:'complete',visits:mouseStates});}
        stage++;due=Date.now()+250;
    }catch(e){finished=true;send({kind:'failed',stage,error:String(e)});}finally{busy=false;}
}});
"""
    info=json.loads((out/'run.json').read_text())
    source=original.split('// Scenario driver',1)[0]
    # This experiment sends keys only. Bind the target UI thread to the
    # job-owned non-input desktop before sending any UI events.
    a=source.index('const station =');b=source.index('const all =',a)
    source=source[:a]+"""
const desktop = fn(user,'GetThreadDesktop','pointer',['uint32'])(uiThread);
const name=Memory.alloc(512),needed=Memory.alloc(4);
if (!fn(user,'GetUserObjectInformationW','bool',['pointer','int','pointer','uint32','pointer'])(desktop,2,name,512,needed) || name.readUtf16String()!==expectedStation)throw Error('owned desktop mismatch');
"""+source[b:]
    source=source.replace('__UI_THREAD_ID__',str(info['tid'])).replace('__OWNED_STATION__','TermForgeUI-'+str(os.getpid())).replace('__HOSTED_CI__','false').replace('__RUN_DIRECTORY_JSON__',json.dumps(out.as_posix()))
    source+=driver.replace('__HELPER__',hex(controller.hwnd))
    info=json.loads((out/'run.json').read_text()); done=threading.Event();msg=[]
    sess=frida.attach(info['pid'])
    try:
        (out/"actual-ui.js").write_text(source,encoding="utf8")
        script=sess.create_script(source)
        def handle(data,unused):
            p=data.get('payload',data)
            if isinstance(p,dict) and (p.get('kind') in ('complete','failed') or 'error' in p or p.get('type')=='error'):
                msg.append(p);done.set()
        script.on('message',handle);script.load();done.wait(48)
        print('UI',msg,flush=True);(out/'evidence.json').write_text(json.dumps(msg))
        return 0 if msg and msg[-1].get('kind')=='complete' else 1
    finally:sess.detach()

from research.ui import launch as owned
from ctypes import wintypes as w
import ctypes as c,os
out=d/('native-mouse-'+str(time.time_ns()))
prepare=owned.prepare;peers=[]
def setup(source,where):
    app=prepare(source,where)
    assert '"text.autoCopySelection": false' in (where/'app/global/wind.config').read_text(encoding='utf-8')
    peer=vt.Peer(where);peers.append(peer)
    sessions=where/'profile/.wind/profiles/default.v10/terminal/user.sessions'
    sessions.write_text(json.dumps([{'session.group':'TermForge Lab','session.label':'TF_KEYS','session.protocol':'Telnet',
        'session.target':'127.0.0.1','session.port':peer.port,'session.uuid':'00000000-0000-4000-8000-000000000001'}]),encoding='utf8')
    return app
def audit(where):
    rows=json.loads((where/'profile/.wind/profiles/default.v10/terminal/user.sessions').read_text(encoding='utf8'))
    assert len(rows)==1 and rows[0]['session.label']=='TF_KEYS' and rows[0]['session.port']==peers[0].port and rows[0]['session.target']=='127.0.0.1'
    (where/'profile-check.json').write_text('{"only_synthetic_session":true}')
owned.prepare=setup;owned.check_profile_scope=audit
errors=[]
def work():
    try:
        for i in range(600):
            if (out/'run.json').exists():break
            time.sleep(.1)
        info=json.loads((out/'run.json').read_text());time.sleep(2)
        from research.ui.focus_owner import ForegroundControl
        global controller
        controller=ForegroundControl("TermForgeUI-"+str(os.getpid()),info["pid"])
        controller.thread.start()
        try:
            if not controller.ready.wait(8) or controller.error: raise RuntimeError(controller.error or "missing hosted foreground gate")
            rc=drive([],out,None,45)
        finally:
            controller.stop.set()
            controller.thread.join(5)
            if controller.thread.is_alive() or controller.error: raise RuntimeError(controller.error or "helper still alive")
        if rc:errors.append('probe returned failure')
    except BaseException as e:errors.append(repr(e))
    finally:
        if peers:peers[0].close()
        if out.is_dir():(out/'STOP').touch()
thread=threading.Thread(target=work,daemon=True);thread.start()
try:owned.launch(root/'local/windterm-official/WindTerm_2.7.0',out,65)
finally:
    for peer in peers:peer.close()
    thread.join(3)
    if (out/'peer.json').exists():print('peer',(out/'peer.json').read_text())
print('errors',errors)
sys.exit(bool(errors))
