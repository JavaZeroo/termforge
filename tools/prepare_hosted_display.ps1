# Windows PowerShell and UI Automation on a disposable hosted runner only.
# Never opt a workstation in by setting the environment variables by hand.
$ErrorActionPreference = 'Stop'
Set-StrictMode -Version Latest
if ($env:GITHUB_ACTIONS -ne 'true' -or $env:RUNNER_ENVIRONMENT -ne 'github-hosted' -or
    $env:GITHUB_EVENT_NAME -ne 'workflow_dispatch' -or $env:GITHUB_REPOSITORY -ne 'JavaZeroo/termforge' -or
    $env:RUNNER_OS -ne 'Windows' -or $env:ImageOS -notin @('win25', 'win25-vs2026') -or
    [string]::IsNullOrWhiteSpace($env:ImageVersion) -or $env:TERMFORGE_HOSTED_DISPLAY -ne '144') {
    throw 'Display setup is restricted to the manual 144 DPI job on the disposable Windows runner.'
}

Add-Type -AssemblyName UIAutomationClient, UIAutomationTypes, System.Windows.Forms
if ([Windows.Forms.Screen]::AllScreens.Count -ne 1 -or [Windows.Forms.SystemInformation]::TerminalServerSession) {
    throw 'Expected a single local monitor on the hosted desktop'
}
Set-DisplayResolution -Width 1920 -Height 1080 -Force
Start-Sleep -Seconds 2

$root = [Windows.Automation.AutomationElement]::RootElement
$descendants = [Windows.Automation.TreeScope]::Descendants
$scaleId = 'SystemSettings_Display_Scaling_ItemSizeOverride_ComboBox'
$condition = New-Object Windows.Automation.PropertyCondition (
    [Windows.Automation.AutomationElement]::AutomationIdProperty, $scaleId)

function Get-DisplaySettingsWindow {
    $processes = @(Get-Process -Name 'SystemSettings', 'ApplicationFrameHost' -ErrorAction SilentlyContinue |
        ForEach-Object { $_.Id })
    $children = [Windows.Automation.TreeScope]::Children
    foreach ($element in $root.FindAll($children, [Windows.Automation.Condition]::TrueCondition)) {
        if ($processes -contains $element.Current.ProcessId -and $element.Current.Name -eq 'Settings') {
            return $element
        }
    }
}

Start-Process -FilePath 'ms-settings:display' -WindowStyle Hidden
$scale = $null
foreach ($attempt in 1..16) {
    Start-Sleep -Milliseconds 750
    $window = Get-DisplaySettingsWindow
    if ($null -eq $window) { continue }
    $scale = $window.FindFirst($descendants, $condition)
    if ($null -ne $scale -and $scale.Current.IsEnabled) { break }
}
if ($null -eq $scale -or -not $scale.Current.IsEnabled) { throw 'Windows scale control unavailable' }
$owner = $scale.Current.ProcessId
if ((Get-Process -Id $owner).Name -ne 'SystemSettings') { throw 'Unexpected display settings owner' }
$scale.GetCurrentPattern([Windows.Automation.ExpandCollapsePattern]::Pattern).Expand()
Start-Sleep -Milliseconds 900
$itemCondition = New-Object Windows.Automation.PropertyCondition (
    [Windows.Automation.AutomationElement]::ControlTypeProperty, [Windows.Automation.ControlType]::ListItem)
$options = @($root.FindAll($descendants, $itemCondition) | Where-Object {
    $_.Current.ProcessId -eq $owner -and $_.Current.Name -match '^\s*150\s*%'
})
if ($options.Count -ne 1 -or -not $options[0].Current.IsEnabled) { throw 'No unique 150% scale option' }
$options[0].GetCurrentPattern([Windows.Automation.SelectionItemPattern]::Pattern).Select()
Start-Sleep -Seconds 3
$window = Get-DisplaySettingsWindow
if ($null -ne $window) {
    $window.GetCurrentPattern([Windows.Automation.WindowPattern]::Pattern).Close()
}
# A fresh process must verify both the monitor and a real HWND. A selected
# setting or GetDpiForSystem alone cannot establish the resulting scale.
$powershellPath = Join-Path $env:SystemRoot 'System32\WindowsPowerShell\v1.0\powershell.exe'
$measurement = & $powershellPath -NoProfile -NonInteractive -File (Join-Path $PSScriptRoot 'probe_windows_display_environment.ps1')
if ($LASTEXITCODE -ne 0) { throw 'Fresh display observation failed' }
$report = $measurement | ConvertFrom-Json
if ($report.monitors.Count -ne 1 -or $report.window_samples.Count -ne 2) {
    throw 'Unexpected monitor topology or observation count'
}
$monitor = $report.monitors[0]
if ($monitor.dpi_hr -ne 0 -or $monitor.dpi_x -ne 144 -or $monitor.dpi_y -ne 144 -or
    $monitor.left -ne 0 -or $monitor.top -ne 0 -or $monitor.right -ne 1920 -or $monitor.bottom -ne 1080) {
    throw 'Monitor did not reach the requested 1920x1080 and 144 DPI'
}
foreach ($reading in $report.window_samples) {
    if (-not $reading.visible -or -not $reading.target_matches -or $reading.window_dpi -ne 144) {
        throw 'Fresh window failed the 144 DPI verification'
    }
}
Write-Host 'Verified a single 1920x1080 monitor and two visible window samples at 144 DPI.'
