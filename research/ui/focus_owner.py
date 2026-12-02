"""Owned Win32 peer window for foreground-switch observation on a disposable runner."""
import ctypes as c
from ctypes import wintypes as w
import os
import threading
import time

class ForegroundControl:
    def __init__(self, desktop, pid):
        self.desktop = desktop
        self.pid = pid
        self.error = None
        self.ready = threading.Event()
        self.stop = threading.Event()
        self.thread = threading.Thread(target=self.run)

    def run(self):
        u = c.WinDLL("user32", use_last_error=True)
        def api(name, result, *arguments):
            f = getattr(u, name)
            f.restype, f.argtypes = result, list(arguments)
            return f
        op = api("OpenDesktopW", w.HANDLE, w.LPCWSTR,w.DWORD,w.BOOL,w.DWORD)
        inp = api("OpenInputDesktop", w.HANDLE, w.DWORD,w.BOOL,w.DWORD)
        close = api("CloseDesktop", w.BOOL,w.HANDLE)
        switch = api("SwitchDesktop", w.BOOL,w.HANDLE)
        info = api("GetUserObjectInformationW", w.BOOL,w.HANDLE,c.c_int,w.LPVOID,w.DWORD,c.POINTER(w.DWORD))
        def name(d):
            n = c.create_unicode_buffer(256)
            size = w.DWORD()
            if not d or not info(d,2,n,c.sizeof(n),c.byref(size)): raise c.WinError(c.get_last_error())
            return n.value
        def check(x):
            if not x: raise c.WinError(c.get_last_error())
            return x
        own = old = hwnd = None
        switched = False
        try:
            if os.environ.get("GITHUB_ACTIONS")!="true" or os.environ.get("RUNNER_ENVIRONMENT")!="github-hosted":
                raise RuntimeError("foreground control requires disposable GitHub-hosted Windows")
            own = check(op(self.desktop,0,False,0x1ff))
            check(name(own)==self.desktop)
            old = check(inp(0,False,0x101))
            check(name(old)!=self.desktop)
            check(api("SetThreadDesktop",w.BOOL,w.HANDLE)(own))
            check(switch(own))
            switched = True
            current = check(inp(0,False,1))
            try: check(name(current)==self.desktop)
            finally: close(current)
            create = api("CreateWindowExW",w.HWND,w.DWORD,w.LPCWSTR,w.LPCWSTR,w.DWORD,c.c_int,c.c_int,c.c_int,c.c_int,w.HWND,w.HMENU,w.HINSTANCE,w.LPVOID)
            hwnd = check(create(0,"STATIC","TermForge focus test",0x00cf0000,20,20,320,180,None,None,None,None))
            api("ShowWindow",w.BOOL,w.HWND,c.c_int)(hwnd,4)
            self.hwnd = hwnd
            self.ready.set()
            getpid = api("GetWindowThreadProcessId",w.DWORD,w.HWND,c.POINTER(w.DWORD))
            activate = api("SetForegroundWindow",w.BOOL,w.HWND)
            peek = api("PeekMessageW",w.BOOL,c.POINTER(w.MSG),w.HWND,w.UINT,w.UINT,w.UINT)
            dispatch = api("DispatchMessageW",c.c_ssize_t,c.POINTER(w.MSG))
            end=time.monotonic()+60
            while time.monotonic()<end and not self.stop.is_set():
                m=w.MSG()
                while peek(c.byref(m),None,0,0,1):
                    if m.message==0x8001:
                        pid=w.DWORD()
                        if not getpid(m.wParam,c.byref(pid)) or pid.value!=self.pid: raise RuntimeError("target ownership mismatch")
                        activate(m.wParam)
                    else: dispatch(c.byref(m))
                self.stop.wait(.01)
        except BaseException as e:
            self.error=str(e);self.ready.set()
        finally:
            if hwnd: api("DestroyWindow",w.BOOL,w.HWND)(hwnd)
            if switched and not switch(old): self.error = "restoring input desktop failed"
            if old: close(old)
            if own: close(own)
