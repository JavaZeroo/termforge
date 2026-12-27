param(
    [Parameter(Mandatory)][string]$Source,
    [Parameter(Mandatory)][string]$Vcpkg,
    [Parameter(Mandatory)][string]$Out,
    [switch]$CandidateOnly,
    [switch]$VerifyMarkRows
)
$ErrorActionPreference = 'Stop'
$PSNativeCommandUseErrorActionPreference = $false
if (-not $IsWindows) {
    throw 'This entry requires Windows and PowerShell 7.'
}
$repo = (Resolve-Path (Join-Path $PSScriptRoot '../../..')).Path
$Source = (Resolve-Path -LiteralPath $Source).Path
$Vcpkg = (Resolve-Path -LiteralPath $Vcpkg).Path
$Out = [IO.Path]::GetFullPath($Out, (Get-Location).Path)
$repositoryPrefix = $repo.TrimEnd('\') + '\'
if ($Out.StartsWith($Source.TrimEnd('\') + '\', [StringComparison]::OrdinalIgnoreCase) -or
    $Out.StartsWith($Vcpkg.TrimEnd('\') + '\', [StringComparison]::OrdinalIgnoreCase)) {
    throw 'Build output must be outside both upstream checkouts.'
}
foreach ($dependency in @($Source, $Vcpkg)) {
    if ($dependency.TrimEnd('\') + '\' -eq $repositoryPrefix) {
        throw 'Use dedicated upstream checkouts.'
    }
}
if (Test-Path -LiteralPath $Out) { throw 'A fresh output directory is required.' }
New-Item -ItemType Directory -Path "$Out/public", "$Out/_private", "$Out/cache" | Out-Null
$state = [ordered]@{
    schema = 'termforge-r29-conpty-map-build-v1'
    purpose = 'fixed-source ConPTY ordered mapping'
    status = 'running'
    termforge_source = (& git -C $repo rev-parse HEAD)
    upstream_source = 'dc8ae365847d41f62d1ebca93815bb00959bc12f'
    vcpkg_source = '927f62e4b8838bd7e441e9c45103a16ffd75007e'
    image_os = $env:ImageOS
    image_version = $env:ImageVersion
    workflow_run = $env:GITHUB_RUN_ID
    workflow_attempt = $env:GITHUB_RUN_ATTEMPT
    configuration = 'Release/x64/v145/WindowsSDK10.0.26100.0'
    stages = @()
}
$currentStage = 'source-identity'
function Save-State {
    $state | ConvertTo-Json -Depth 12 | Set-Content -LiteralPath "$Out/public/summary.json" -Encoding utf8
}
function Digest([string]$Path) {
    (Get-FileHash -LiteralPath $Path -Algorithm SHA256).Hash.ToLowerInvariant()
}
function Invoke-Native([string]$Name, [string]$Executable, [string[]]$Arguments, [switch]$AllowFailure) {
    $script:currentStage = $Name
    $clock = [Diagnostics.Stopwatch]::StartNew()
    Set-Content -LiteralPath "$Out/_private/$Name.log" -Value '' -NoNewline -Encoding utf8
    & $Executable @Arguments 2>&1 | Tee-Object -FilePath "$Out/_private/$Name.log" | Out-Host
    $code = $LASTEXITCODE
    $state.stages += [ordered]@{name=$Name; exit_code=$code; elapsed_seconds=$clock.Elapsed.TotalSeconds; log_sha256=(Digest "$Out/_private/$Name.log")}
    Save-State
    if ($code -ne 0 -and -not $AllowFailure) { throw "Stage $Name failed with exit code $code." }
    return $code
}
function Build-Project([string]$Name, [string]$Project) {
    [void](Invoke-Native $Name 'msbuild.exe' @($Project, '/nologo', '/restore', '/m:1', '/nr:false', '/v:minimal',
        '/p:Configuration=Release', '/p:Platform=x64', '/p:PlatformToolset=v145',
        '/p:WindowsTargetPlatformVersion=10.0.26100.0', '/p:CL_MPCount=1', '/p:UseMultiToolTask=false',
        "/p:VCToolsVersion=$env:VCToolsVersion", "/p:SolutionDir=$Source\", "/p:VcpkgRoot=$Vcpkg\"))
}
function Build-HostPair([string]$Prefix) {
    Build-Project "$Prefix-propsheet-build" 'src/propsheet/propsheet.vcxproj'
    Build-Project "$Prefix-host-build" 'src/host/exe/Host.EXE.vcxproj'
    Build-Project "$Prefix-dll-build" 'src/winconpty/dll/winconptydll.vcxproj'
}
function Copy-Pair([string]$Directory) {
    New-Item -ItemType Directory -Path "$Out/$Directory" | Out-Null
    $files = [ordered]@{}
    foreach ($name in @('OpenConsole.exe', 'conpty.dll')) {
        $binary = "$Source/bin/x64/Release/$name"
        $files[$name] = [ordered]@{sha256=(Digest $binary); bytes=(Get-Item -LiteralPath $binary).Length}
        Copy-Item -LiteralPath $binary -Destination "$Out/$Directory/$name"
        if ((Digest "$Out/$Directory/$name") -ne $files[$name].sha256) { throw 'Copied pair identity differs.' }
    }
    return $files
}

try {
    Save-State
    if ((& git -C $Source rev-parse HEAD) -ne $state.upstream_source) { throw 'Wrong Terminal source.' }
    if ((& git -C $Vcpkg rev-parse HEAD) -ne $state.vcpkg_source) { throw 'Wrong vcpkg source.' }
    $state.vcpkg_shallow = (& git -C $Vcpkg rev-parse --is-shallow-repository)
    if ($LASTEXITCODE -ne 0 -or $state.vcpkg_shallow -ne 'false') { throw 'Pinned port versions require the full vcpkg Git history.' }
    if (@(& git -C $Source status --porcelain).Count -ne 0) { throw 'Upstream checkout is dirty.' }
    $sourceHashes = [ordered]@{
        'src/buffer/out/Row.cpp' = 'c378eeca8233b3a2c3bc91e3eb83b0f18e5556102ca494502a86b12c7fc6025a'
        'src/buffer/out/Row.hpp' = '6b1cc3b3fbdd7e64afdf65b034c13d77c736aed06e7353a0459f4fb2df5a4aa9'
        'src/buffer/out/textBuffer.cpp' = 'dc25f6e18843c2edad5c74ca32a16e376d3c03b227fc2a35cda3735c4b3061ad'
        'src/buffer/out/textBuffer.hpp' = '27dd2ed20e7b19508b0e4a2adfc9490b10e3515aef7dcb62d751472c029afd0a'
        'src/buffer/out/ut_textbuffer/ReflowTests.cpp' = 'a20ec86dff85bb27cfb5fa0b992bf5517b83a1b38024ad2d606e948483ff377e'
        'src/host/ConsoleArguments.cpp' = '238fad43ee223c48ebd28046b90eaadc2733bfe1f9ec1dba00675d72a86e70b3'
        'src/host/ConsoleArguments.hpp' = '2f544bf77104ef74a9538298b4c1c3ec97db28097dd4a72e3c87886534fed81d'
        'src/host/PtySignalInputThread.cpp' = '285f07b9881b9bc08009093c42969ffc7e9b45124f70c81653a578447e579ecb'
        'src/host/PtySignalInputThread.hpp' = '97326cdf181b11aa9129030e6090b11d2107c4872bda100e69d0ab0bb8e048db'
        'src/host/VtInputThread.cpp' = '05c7915efcf84e62bd590429f4d6187fb13cf4c6c5c61cf9656b41f49c148b62'
        'src/host/VtInputThread.hpp' = '925cf01d1ec32a45849f00c6dc5b593ec55961b15c60467f0d1a03c05008e703'
        'src/host/VtIo.cpp' = '0e900b12f0595424a996442417fe1493212c1f2d6d52c3e2b808713ed167ed04'
        'src/host/VtIo.hpp' = 'acde4ec0c363930dfb7cdab0f7c6c99a77cc00d7c64093c464ab0fa91ccfa486'
        'src/host/_stream.cpp' = 'dfbb3225b3c41ecf3f996fb2baf66dd596fb2b57f09f7352ce556a27f37c7d92'
        'src/host/consoleInformation.cpp' = '610de3547cbe9829bd2d37c5d40c608214a321b3f0be6b6966770b321e14b838'
        'src/host/directio.cpp' = 'e7c0ef6142cafdfa35df6eade312a3e626fb0feba455cd546a6c25a7a487d0b9'
        'src/host/getset.cpp' = 'aab0a2d8c6b4f50e3ab37d6454797a91850f1b0e325e289ea378210eb6012187'
        'src/host/inputBuffer.cpp' = '6a08be44e0313a906700e613f030be7b8739cd9bb7bbfa78551bd930bb40a9dc'
        'src/host/inputBuffer.hpp' = '740cf09cc49a0e91ff98fb84735c48842c0cdac035047354784fd5ae0b92a8ea'
        'src/host/output.cpp' = '56dafa59711fe591b6bd6eaae934079252720621a41ccf775fd5a56731881cdd'
        'src/host/screenInfo.cpp' = 'fced7e15d63ce8e7cf791d09fd1ba57a46a7bf65430e8770a372340650b483b0'
        'src/host/screenInfo.hpp' = 'a6ea94d71190d758429a8684887d5a60809cee1b5da4c7364facebfe9cfb003c'
        'src/host/stream.cpp' = '78c7275b5769a4462b9d4dcaf3466d1a5b9d4a28b7a860458b1cb0f3cecfe72d'
        'src/terminal/adapter/adaptDispatch.cpp' = '8a3efbcb63c1023dc138e49aed90eeb36ac75f67de1a348ab969440894813560'
        'src/terminal/adapter/adaptDispatch.hpp' = 'db406433e54c4b8857da7aa686ee4cc481e419b4f5b735b742dca5804e00939f'
        'src/terminal/parser/InputStateMachineEngine.cpp' = '08bb07a77eeead47dec9fbae36e315389446021255f5b0378a4f1fd014ffc621'
        'src/terminal/parser/InputStateMachineEngine.hpp' = 'e53ab3bb93432070dbeafa1ef29d6518d0aef7d007d837124fa535f08e640524'
        'src/terminal/parser/stateMachine.cpp' = 'e2df56e5a9f268ef263c6cceb3cc325333caf702a532d9b6a47be8a5f8c261e8'
        'src/terminal/parser/stateMachine.hpp' = '20631079abec931887f45a6acc4602c5e3b88c01ab841cc8bdf6bd0ea70952b0'
        'src/types/CodepointWidthDetector.cpp' = 'b41c3a844a313c6f61ae04322440296308830920c21f110034e20ae415ac6d5f'
        'src/types/inc/CodepointWidthDetector.hpp' = '568206b208302fc83b67149f4f83f6e8e308d71196a484cc4682ddeb1fc79b3d'
        'src/winconpty/dll/winconpty.def' = 'c91709c990b832ec64e121ffa12541bf5a3b3f69a7ef26b67a80893a5608d02b'
        'src/winconpty/winconpty.cpp' = '37db0407bb0193d4ce26e5a8aa96fbed24b63e9e07f56ca201cbc3f840670c0c'
    }
    foreach ($file in $sourceHashes.Keys) {
        if ((Digest (Join-Path $Source $file)) -ne $sourceHashes[$file]) { throw "Source hash differs: $file" }
    }
    $state.source_hashes = $sourceHashes
    $patch = "$PSScriptRoot/r29-native-map.patch"
    $state.patch_sha256 = Digest $patch
    # Use the canonical newline of each upstream file in the patch.
    $applicablePatch = "$Out/_private/r29-native-map.patch"
    $patchText = [IO.File]::ReadAllText($patch).Replace("`r`n", "`n")
    $patchSections = [regex]::Split($patchText, '(?m)(?=^diff --git )')
    $appliedSections = foreach ($section in $patchSections) {
        if ($section -match '(?m)^diff --git a/([^ ]+) b/' -and
            [IO.File]::ReadAllText((Join-Path $Source $Matches[1])).Contains("`r`n")) {
            $section.Replace("`n", "`r`n")
        } else {
            $section
        }
    }
    [IO.File]::WriteAllText($applicablePatch, ($appliedSections -join ''))
    $state.applied_patch_sha256 = Digest $applicablePatch
    $state.source_hashes_verified = $true
    $triplet = Get-Content -Raw -LiteralPath "$Source/dep/vcpkg-overlay-triplets/x64-windows-static.cmake"
    if ($triplet -notmatch 'set\(VCPKG_PLATFORM_TOOLSET v145\)') { throw 'Unexpected upstream toolset requirement.' }

    $currentStage = 'toolchain'
    $vswhere = "${env:ProgramFiles(x86)}/Microsoft Visual Studio/Installer/vswhere.exe"
    $vs = & $vswhere -latest -products '*' -version '[18.0,19.0)' -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
    if ($LASTEXITCODE -ne 0 -or -not $vs) { throw 'The pinned triplet requires an installed v145 toolchain.' }
    Import-Module "$vs/Common7/Tools/Microsoft.VisualStudio.DevShell.dll"
    Enter-VsDevShell -VsInstallPath $vs -SkipAutomaticLocation -DevCmdArguments '-arch=x64 -host_arch=x64 -winsdk=10.0.26100.0'
    if ($env:VisualStudioVersion -notlike '18.*') { throw 'Expected the v145 Visual Studio environment.' }
    $state.tools = [ordered]@{visual_studio=$env:VisualStudioVersion; msvc=$env:VCToolsVersion;
        sdk=$env:WindowsSDKVersion; compiler_sha256=(Digest (Get-Command cl.exe).Source);
        msbuild_sha256=(Digest (Get-Command msbuild.exe).Source)}
    $env:VCPKG_ROOT = $Vcpkg
    $env:VCPKG_DISABLE_METRICS = '1'
    $env:VCPKG_MAX_CONCURRENCY = '1'
    $env:VCPKG_DOWNLOADS = "$Out/cache/vcpkg-downloads"
    $env:VCPKG_DEFAULT_BINARY_CACHE = "$Out/cache/vcpkg-binary"
    $env:VCPKG_BINARY_SOURCES = "clear;files,$env:VCPKG_DEFAULT_BINARY_CACHE,readwrite"
    $env:NUGET_PACKAGES = "$Out/cache/nuget-global"
    $env:NUGET_HTTP_CACHE_PATH = "$Out/cache/nuget-http"
    $env:NUGET_PLUGINS_CACHE_PATH = "$Out/cache/nuget-plugins"
    foreach ($folder in @($env:VCPKG_DOWNLOADS, $env:VCPKG_DEFAULT_BINARY_CACHE, $env:NUGET_PACKAGES,
                         $env:NUGET_HTTP_CACHE_PATH, $env:NUGET_PLUGINS_CACHE_PATH)) {
        New-Item -ItemType Directory -Path $folder | Out-Null
    }
    Set-Location -LiteralPath $Source
    [void](Invoke-Native 'vcpkg-tool-download' 'curl.exe' @('--fail', '--location', '--silent', '--show-error',
        '--connect-timeout', '10', '--max-time', '180', '--retry', '0', '--output', "$Vcpkg/vcpkg.exe",
        'https://github.com/microsoft/vcpkg-tool/releases/download/2026-04-08/vcpkg.exe'))
    $state.vcpkg_exe_sha256 = Digest "$Vcpkg/vcpkg.exe"
    if ($state.vcpkg_exe_sha256 -ne 'f1edbf3a39de350e2bb065214fdc057111aa87a2e2ed9a7dcb8ddc86e17751b9') { throw 'vcpkg release digest differs.' }
    [void](Invoke-Native 'vcpkg-version' "$Vcpkg/vcpkg.exe" @('version', '--disable-metrics'))
    [void](Invoke-Native 'nuget-restore' "$Source/dep/nuget/nuget.exe" @('restore', "$Source/dep/nuget/packages.config",
        '-ConfigFile', "$Source/NuGet.Config", '-PackagesDirectory', "$Source/packages", '-DisableParallelProcessing', '-NonInteractive'))

    [void](Invoke-Native 'candidate-patch-check' 'git' @('apply', '--unidiff-zero', '--check', $applicablePatch))

    if (-not $CandidateOnly) {
        # Single-project builds do not inherit OpenConsole.slnx BuildDependency edges.
        Build-Project 'baseline-proxy-build' 'src/host/proxy/Host.Proxy.vcxproj'
        Build-Project 'baseline-types-build' 'src/types/lib/types.vcxproj'
        Build-Project 'baseline-buffer-build' 'src/buffer/out/lib/bufferout.vcxproj'
        Build-Project 'baseline-render-base-build' 'src/renderer/base/lib/base.vcxproj'
        Build-Project 'baseline-render-gdi-build' 'src/renderer/gdi/lib/gdi.vcxproj'
        Build-HostPair 'baseline'
        $currentStage = 'baseline-pair-identity'
        $state.baseline_files = Copy-Pair 'baseline-pair'
    }

    [void](Invoke-Native 'candidate-patch' 'git' @('apply', '--unidiff-zero', $applicablePatch))
    $expectedFiles = @($sourceHashes.Keys)
    if ((@(& git diff --name-only) -join ',') -ne ($expectedFiles -join ',')) { throw 'Unexpected patched source files.' }
    $state.candidate_source_hashes = [ordered]@{}
    foreach ($file in $expectedFiles) { $state.candidate_source_hashes[$file] = Digest (Join-Path $Source $file) }
    $state.layout_sources = [ordered]@{}
    $revision = Get-Content -Raw -LiteralPath "$repo/third_party/conpty/source-revision.json" | ConvertFrom-Json -AsHashtable
    foreach ($name in $revision.layout_sources.Keys) {
        $digest = Digest (Join-Path $repo $name)
        if ($digest -ne $revision.layout_sources[$name]) { throw "Wrong layout source: $name" }
        $state.layout_sources[$name] = $digest
    }
    $env:CL = '/I"' + $PSScriptRoot + '" ' + $env:CL
    Build-Project 'candidate-proxy-build' 'src/host/proxy/Host.Proxy.vcxproj'
    Build-Project 'candidate-types-build' 'src/types/lib/types.vcxproj'
    Build-Project 'candidate-buffer-build' 'src/buffer/out/lib/bufferout.vcxproj'
    Build-Project 'candidate-render-base-build' 'src/renderer/base/lib/base.vcxproj'
    Build-Project 'candidate-render-gdi-build' 'src/renderer/gdi/lib/gdi.vcxproj'
    Build-HostPair 'candidate'
    if ($VerifyMarkRows) {
        Build-Project 'candidate-mark-row-tests' 'src/buffer/out/ut_textbuffer/TextBuffer.Unit.Tests.vcxproj'
        $runner = "$Source/packages/Microsoft.Taef.10.100.251104001/build/Binaries/x64/TE.exe"
        $testDll = "$Source/bin/x64/Release/TextBuffer.Unit.Tests.dll"
        [void](Invoke-Native 'candidate-mark-row-tests-run' $runner @($testDll, '/name:ReflowTests::TermForgeDenseMarkedRowOffsets'))
        if (-not (Select-String -Quiet -LiteralPath "$Out/_private/candidate-mark-row-tests-run.log" -Pattern 'Total=1, Passed=1, Failed=0')) {
            throw 'The selected native marked-row test did not report a pass.'
        }
    }
    $currentStage = 'candidate-pair-identity'
    $state.candidate_files = Copy-Pair 'candidate-pair'
    if (-not $CandidateOnly -and
        $state.candidate_files['OpenConsole.exe'].sha256 -eq $state.baseline_files['OpenConsole.exe'].sha256) {
        throw 'Candidate host is unchanged.'
    }
    $state.status = 'built'
    Save-State
    foreach ($directory in $(if ($CandidateOnly) { 'candidate-pair' } else { 'baseline-pair', 'candidate-pair' })) {
        Copy-Item -LiteralPath "$Out/public/summary.json", $patch, "$Source/LICENSE", "$Source/NOTICE.md" -Destination "$Out/$directory"
    }

} catch {
    $state.status = 'failed'
    $state.failed_stage = $currentStage
    throw
} finally {
    Save-State
}
