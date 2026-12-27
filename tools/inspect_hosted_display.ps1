$ErrorActionPreference='Stop'
Set-StrictMode -Version Latest
if ($env:GITHUB_ACTIONS -ne 'true' -or $env:RUNNER_ENVIRONMENT -ne 'github-hosted' -or
    $env:RUNNER_OS -ne 'Windows' -or $env:GITHUB_REPOSITORY -ne 'JavaZeroo/termforge' -or
    $env:ImageOS -notin @('win22', 'win25', 'win25-vs2026') -or [string]::IsNullOrWhiteSpace($env:ImageVersion)) {
    throw "Refusing display investigation outside the designated disposable GitHub-hosted Windows job. repo=$env:GITHUB_REPOSITORY runner=$env:RUNNER_ENVIRONMENT os=$env:RUNNER_OS image=$env:ImageOS version=$env:ImageVersion"
}
Add-Type -TypeDefinition @'
using System;
using System.Runtime.InteropServices;
using System.Collections.Generic;
public static class HostedModes {
 [StructLayout(LayoutKind.Sequential,CharSet=CharSet.Unicode)] public struct Mode {
   [MarshalAs(UnmanagedType.ByValTStr,SizeConst=32)] public string device;
   public ushort spec,version,size,extra;
   public uint fields;
   public int x,y;
   public uint orientation,fixedOutput;
   public short color,duplex,yres,tt,collate;
   [MarshalAs(UnmanagedType.ByValTStr,SizeConst=32)] public string form;
   public ushort logical;
   public uint bpp,width,height,flags,hz,icm,method,media,dither,reserved1,reserved2,panX,panY;
 }
 [DllImport("user32.dll",CharSet=CharSet.Unicode)] static extern bool EnumDisplaySettings(string device, int n, ref Mode mode);
 [DllImport("user32.dll")] static extern IntPtr SetThreadDpiAwarenessContext(IntPtr context);
 [DllImport("user32.dll")] static extern uint GetDpiForSystem();
 [DllImport("user32.dll")] static extern int GetSystemMetrics(int n);
 public static void Inspect() {
  SetThreadDpiAwarenessContext(new IntPtr(-4));
  var modes=new HashSet<string>();
  Mode m=new Mode(); m.size=(ushort)Marshal.SizeOf(m);
  if (m.size!=220 || !EnumDisplaySettings(null,-1,ref m)) throw new Exception("cannot read display mode");
  Console.WriteLine("Current {0}x{1} {2} bpp, system DPI {3}, monitors {4}, remote {5}",m.width,m.height,m.bpp,GetDpiForSystem(),GetSystemMetrics(80),GetSystemMetrics(0x1000));
  for (int i=0;i<512 && EnumDisplaySettings(null,i,ref m);i++) if (m.bpp==32) modes.Add(m.width+"x"+m.height);
  Console.WriteLine("Enumerated "+String.Join(", ",modes));
 }
}
'@
[HostedModes]::Inspect()
Add-Type -AssemblyName UIAutomationClient,UIAutomationTypes
$root=[Windows.Automation.AutomationElement]::RootElement
$all=[Windows.Automation.Condition]::TrueCondition
$children=[Windows.Automation.TreeScope]::Children
$desc=[Windows.Automation.TreeScope]::Descendants
function Get-SettingsWindow {
  $pids=@(Get-Process -Name 'SystemSettings','ApplicationFrameHost' -ErrorAction SilentlyContinue | ForEach-Object {$_.Id})
  foreach($el in $root.FindAll($children,$all)) {
    if ($pids -contains $el.Current.ProcessId -and $el.Current.Name -eq 'Settings') {return $el}
  }
  return $null
}
function Get-DisplayControls($window) {
  foreach($item in $window.FindAll($desc,$all)) {
    $id=$item.Current.AutomationId
    $type=$item.Current.ControlType.ProgrammaticName
    if ($type -match 'ComboBox|Slider' -or $id -match 'Dpi|Resolution|Scale|Scaling|DesktopSize') {
      [pscustomobject]@{type=$type;id=$id;enabled=$item.Current.IsEnabled;name=$item.Current.Name.Substring(0,[Math]::Min($item.Current.Name.Length,110))}
    }
  }
}
Write-Host "Display resolution command present $([bool](Get-Command 'Set-DisplayResolution' -ErrorAction SilentlyContinue))"
$resolution = Get-Command 'Set-DisplayResolution' -ErrorAction Stop
Set-DisplayResolution -Width 1920 -Height 1080 -Force
Start-Sleep -Seconds 2
[HostedModes]::Inspect()
Start-Process -FilePath 'ms-settings:display' -WindowStyle Hidden
$window=$null
foreach($attempt in 1..16) {
  Start-Sleep -Milliseconds 750
  $window=Get-SettingsWindow
  if ($null -ne $window) {
    $controls=@(Get-DisplayControls $window)
    if ($controls.Count -gt 0) {break}
  }
}
if ($null -ne $window) {
  Write-Host 'Settings accessible'
  @(Get-DisplayControls $window) | ConvertTo-Json -Depth 3 -Compress
} else {
  Write-Host 'Settings not found'
  $procs=@(Get-Process -Name 'SystemSettings','ApplicationFrameHost' -ErrorAction SilentlyContinue | ForEach-Object {$_.Name})
  Write-Host "Settings processes $($procs -join ', ')"
}

if ($null -eq $window) {throw 'No display settings window'}
$id='SystemSettings_Display_Scaling_ItemSizeOverride_ComboBox'
$condition=New-Object Windows.Automation.PropertyCondition ([Windows.Automation.AutomationElement]::AutomationIdProperty,$id)
$scale=$window.FindFirst($desc,$condition)
if ($null -eq $scale -or -not $scale.Current.IsEnabled) {throw 'Scale control not ready'}
$pidSettings=$scale.Current.ProcessId
if ((Get-Process -Id $pidSettings).Name -ne 'SystemSettings') {throw 'Settings control not owned by SystemSettings'}
$pattern=$scale.GetCurrentPattern([Windows.Automation.ExpandCollapsePattern]::Pattern)
$pattern.Expand()
Start-Sleep -Milliseconds 900
$itemCondition=New-Object Windows.Automation.PropertyCondition ([Windows.Automation.AutomationElement]::ControlTypeProperty,[Windows.Automation.ControlType]::ListItem)
$items=@($root.FindAll($desc,$itemCondition) | Where-Object {$_.Current.ProcessId -eq $pidSettings -and $_.Current.Name -match '^\s*\d+\s*%'})
Write-Host "Scale choices $(@($items|ForEach-Object {$_.Current.Name}) -join ', ')"
$wanted=@($items | Where-Object {$_.Current.Name -match '^\s*150\s*%'})
if($wanted.Count -ne 1 -or -not $wanted[0].Current.IsEnabled) {throw 'Missing unique 150% option'}
$selection=$wanted[0].GetCurrentPattern([Windows.Automation.SelectionItemPattern]::Pattern)
$selection.Select()
Start-Sleep -Seconds 3
[HostedModes]::Inspect()
$window=Get-SettingsWindow
if($null -ne $window) {
  $window.GetCurrentPattern([Windows.Automation.WindowPattern]::Pattern).Close()
}
Start-Sleep -Milliseconds 900
