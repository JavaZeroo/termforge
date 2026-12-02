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
src=src.replace('content = payload(self.state["columns"])','content = b"TF_FOCUS_DEFAULT\\r\\n"')
src=src.replace('                self.state["received_hex"] = received.hex()', '''                completed=received.count(124)
                if completed != self.state.get("completed",0):
                    if completed==1: connection.sendall(b"\\x1b[?1004hTF_FOCUS_APP\\r\\n")
                    if completed==2: connection.sendall(b"\\x1b[?1004lTF_FOCUS_RESET\\r\\n")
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
        else if(stage>=3 && stage<=5){
            scan();
            const expected=['TF_FOCUS_DEFAULT','TF_FOCUS_APP','TF_FOCUS_RESET'][stage-3];
            if(!editor||engine===null)return;
            const present=evalText('JSON.stringify((function(){var t=window.activeText;if(!t)return [];var lines=[];for(var i=0;i<6;i++)lines.push(t.lineText(i));return lines;})())');
            if(!present||!JSON.parse(present).some(s=>typeof s==='string'&&s.includes(expected)))return;
            if(!globalThis.fVisits)globalThis.fVisits=[];
            const action=globalThis.fphase||0;
            const mainH=ptr(winId(main).toString());
            const appstate=fn(gui,'?applicationState@QGuiApplication@@SA?AW4ApplicationState@Qt@@XZ','int',[]);
            const helper=ptr('__HELPER__');
            const fg=fn(user,'GetForegroundWindow','pointer',[])();
            const activate=fn(user,'SetForegroundWindow','int',['pointer']);
            const post=fn(user,'PostMessageW','int',['pointer','uint32','pointer','pointer']);
            const needHelper=action===1;
            if (needHelper ? !fg.equals(helper)||appstate()!==2 : !fg.equals(mainH)||appstate()!==4) {
                if (!globalThis.fWait) globalThis.fWait=Date.now();
                if(Date.now()-fWait>4000) throw Error('foreground gate stage '+stage+' phase '+action+' main='+fg.equals(mainH)+' helper='+fg.equals(helper)+' qt='+appstate());
                if(action===0){activate(mainH);if(fg.equals(helper))post(helper,0x8001,mainH,ptr(0));}
                due=Date.now()+80;return;
            }
            globalThis.fWait=0;
            fVisits.push({mode:stage-3,phase:action,fg:fg.equals(mainH)?'terminal':'helper',qt:appstate()});
            if(action===0){focus(editor,7);activate(helper);}
            if(action===1){post(helper,0x8001,mainH,ptr(0));}
            if(action<2){globalThis.fphase=action+1;due=Date.now()+300;return;}
            globalThis.fphase=0;focus(editor,7);key(editor,124,0,'|');
        } else if(stage===6){if((peerState()||{}).completed!==3)return;finished=true;send({kind:'complete',visits:fVisits});}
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
out=d/('focus-window-'+str(time.time_ns()))
prepare=owned.prepare;peers=[]
def setup(source,where):
    app=prepare(source,where); peer=vt.Peer(where);peers.append(peer)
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
