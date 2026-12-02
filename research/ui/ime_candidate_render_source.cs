using System;
using System.Collections.Generic;
using System.Diagnostics;
using System.Drawing;
using System.Runtime.InteropServices;
using System.Security.Cryptography;
using System.Text;
using Accessibility;

namespace TermForge.ImeResearch
{
    public static class CandidateSource
    {
        [StructLayout(LayoutKind.Sequential)] struct Bounds { public int Left, Top, Right, Bottom; }
        [StructLayout(LayoutKind.Sequential)] struct ScreenPoint { public int X,Y; }
        delegate bool Visit(IntPtr window, IntPtr parameter);
        [DllImport("user32")] static extern bool EnumWindows(Visit visit, IntPtr parameter);
        [DllImport("user32")] static extern bool GetWindowRect(IntPtr window, out Bounds bounds);
        [DllImport("user32")] static extern bool IsWindowVisible(IntPtr window);
        [DllImport("user32")] static extern uint GetWindowThreadProcessId(IntPtr window, out uint pid);
        [DllImport("user32", CharSet=CharSet.Unicode)] static extern int GetClassName(IntPtr window, StringBuilder name, int count);
        [DllImport("user32")] static extern IntPtr WindowFromPhysicalPoint(ScreenPoint point);
        [DllImport("user32")] static extern IntPtr GetAncestor(IntPtr window, uint flags);
        [DllImport("user32")] static extern IntPtr GetWindow(IntPtr window, uint command);
        [DllImport("user32")] static extern bool PrintWindow(IntPtr window, IntPtr dc, uint flags);
        [DllImport("dwmapi")] static extern int DwmGetWindowAttribute(IntPtr window, uint attribute, out int value, int size);
        [DllImport("oleacc")] static extern int AccessibleObjectFromPoint(ScreenPoint pt, [MarshalAs(UnmanagedType.Interface)]out IAccessible accessible, [MarshalAs(UnmanagedType.Struct)]out object child);
        [DllImport("oleacc")] static extern int WindowFromAccessibleObject(IAccessible accessible, out IntPtr window);

        static Rectangle WindowRect(IntPtr window)
        {
            Bounds b;
            if (!GetWindowRect(window, out b)) return Rectangle.Empty;
            return Rectangle.FromLTRB(b.Left,b.Top,b.Right,b.Bottom);
        }

        static string ClassName(IntPtr window)
        {
            var text = new StringBuilder(256);
            GetClassName(window, text, text.Capacity);
            return text.ToString();
        }

        static string Owner(IntPtr window, uint productPid)
        {
            uint pid;
            if (window == IntPtr.Zero || GetWindowThreadProcessId(window, out pid) == 0) return "none";
            if (pid == productPid) return "test-product";
            try {
                using (var process = Process.GetProcessById((int)pid)) {
                    var name = process.ProcessName;
                    if (process.SessionId != Process.GetCurrentProcess().SessionId ||
                        (name != "TextInputHost" && name != "ChsIME")) return "other";
                    var prefix = Environment.GetFolderPath(Environment.SpecialFolder.Windows) + "\\";
                    return process.MainModule.FileName.StartsWith(prefix, StringComparison.OrdinalIgnoreCase) ? name : "other";
                }
            } catch (System.ComponentModel.Win32Exception) { return "unresolved"; }
              catch (ArgumentException) { return "exited"; }
              catch (InvalidOperationException) { return "exited"; }
        }

        static int[] Edges(Rectangle rect) { return new[] {rect.Left,rect.Top,rect.Right,rect.Bottom}; }

        static Dictionary<string,object> Sample(Bitmap image, Rectangle region)
        {
            var bytes = new byte[region.Width * region.Height * 3];
            int pos = 0, light = 0;
            var colors = new HashSet<int>();
            for (int y=region.Top; y<region.Bottom; ++y)
                for (int x=region.Left; x<region.Right; ++x) {
                    Color c=image.GetPixel(x,y);
                    bytes[pos++]=c.R; bytes[pos++]=c.G; bytes[pos++]=c.B;
                    colors.Add((c.R<<16)|(c.G<<8)|c.B);
                    if(c.R >= 240 && c.G >= 240 && c.B >= 240) ++light;
                }
            using (var sha = SHA256.Create())
                return new Dictionary<string,object> {
                    {"rgb_sha256",BitConverter.ToString(sha.ComputeHash(bytes)).Replace("-","").ToLowerInvariant()},
                    {"colors",colors.Count}, {"light_pixels",light}, {"pixels",region.Width*region.Height}
                };
        }

        static Dictionary<string,object> Point(int x, int y, uint pid)
        {
            var point=new ScreenPoint {X=x,Y=y};
            var window=WindowFromPhysicalPoint(point);
            var row=new Dictionary<string,object> {
                {"xy",new[]{x,y}}, {"hit",Owner(window,pid)}, {"hit_class",ClassName(window)},
                {"hit_root",Owner(GetAncestor(window,2),pid)}
            };
            IAccessible obj=null;
            try {
                object child;
                int hr=AccessibleObjectFromPoint(point,out obj,out child);
                row["msaa_hresult"]=hr;
                if (hr==0 && obj!=null) {
                    IntPtr accWindow;
                    int windowHr=WindowFromAccessibleObject(obj,out accWindow);
                    row["msaa_window_hresult"]=windowHr;
                    row["msaa_window"]=Owner(accWindow,pid);
                    row["msaa_class"]=ClassName(accWindow);
                    string name=obj.get_accName(child);
                    row["msaa_fixed_term"]=name!=null && name.Contains("\u4f60\u597d");
                    row["msaa_role"]=Convert.ToString(obj.get_accRole(child));
                }
            } catch (COMException e) {row["msaa_error_hresult"]=e.ErrorCode;}
            finally {if (obj!=null && Marshal.IsComObject(obj)) Marshal.ReleaseComObject(obj);}
            return row;
        }

        public static Dictionary<string,object> Inspect(IntPtr owned, uint pid, string screenshot)
        {
            // The optical sample comes from a previous, independently measured geometry on this 96 DPI fixture.
            var app=WindowRect(owned);
            var region=Rectangle.FromLTRB(app.Left+20,app.Top+126,app.Left+657,app.Top+141);
            var windows=new List<Dictionary<string,object>>();
            var hits=new List<Dictionary<string,object>>();
            using (var screen = new Bitmap(screenshot)) {
                if (screen.Width!=1024 || screen.Height!=768 || !new Rectangle(0,0,1024,768).Contains(region))
                    throw new InvalidOperationException("Screen or physical sample outside frozen fixture");
                foreach (int offset in new[]{18,48,94,318}) hits.Add(Point(region.Left+offset,region.Top+7,pid));
                if (!EnumWindows(delegate(IntPtr w, IntPtr unused) {
                    var r=WindowRect(w);
                    if (!IsWindowVisible(w) || !r.IntersectsWith(region)) return true;
                    int cloak;
                    int hr=DwmGetWindowAttribute(w,14,out cloak,4);
                    var owner=Owner(w,pid);
                    var item=new Dictionary<string,object> {
                        {"z_index",windows.Count},{"source",owner},{"class",ClassName(w)},{"rect",Edges(r)},
                        {"cloaked",hr==0?(int?)cloak:null}, {"covered_entire_sample",r.Contains(region)},
                        {"owned_by_product",GetAncestor(GetWindow(w,4),2)==owned}
                    };
                    windows.Add(item);
                    if (windows.Count>48) return false;
                    if ((owner=="test-product" || owner=="TextInputHost" || owner=="ChsIME") &&
                        hr==0 && cloak==0 && r.Contains(region) && r.Width>0 && r.Height>0 &&
                        r.Width<=1536 && r.Height<=1024) {
                        using (var render=new Bitmap(r.Width,r.Height)) {
                            using (var g=Graphics.FromImage(render)) {
                                g.Clear(Color.Fuchsia);
                                var dc=g.GetHdc();
                                try {item["print_ok"]=PrintWindow(w,dc,0);}
                                finally {g.ReleaseHdc(dc);}
                            }
                            var local=region;
                            local.Offset(-r.Left,-r.Top);
                            item["print_sample"]=Sample(render,local);
                        }
                    }
                    return true;
                },IntPtr.Zero)) throw new InvalidOperationException("Top-level enumeration failed");
                return new Dictionary<string,object> {
                    {"app",Edges(app)},{"region",Edges(region)},{"screen_sample",Sample(screen,region)},
                    {"hits",hits},{"intersecting_windows",windows}
                };
            }
        }
    }
}
