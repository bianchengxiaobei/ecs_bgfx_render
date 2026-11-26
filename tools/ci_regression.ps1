[CmdletBinding()]
param(
    [ValidateSet('Debug', 'RelWithDebInfo')]
    [string]$Configuration = 'RelWithDebInfo',
    [string]$BuildPreset = '',
    [switch]$SkipBuild,
    [switch]$SkipBench,
    [switch]$SkipVulkan,
    [switch]$ShaderBuild,
    [string]$ReportPath = 'build/ci/m11_report.txt',
    [string]$Shaderc = 'E:/Learn/hdrp-bgfx/build/vs2022/_deps/bgfx.cmake-build/cmake/bgfx/RelWithDebInfo/shaderc.exe',
    [string]$BgfxSource = 'E:/Learn/hdrp-bgfx/build/vs2022/_deps/bgfx-src'
)

$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
$reportDir = Join-Path $root 'build/ci'
$logLines = New-Object System.Collections.Generic.List[string]

function Write-Log([string]$Message) {
    Write-Host $Message
    $script:logLines.Add($Message)
}

function Stop-Case([string]$Message) {
    Write-Log "FAIL $Message"
    throw $Message
}

function Invoke-Process([string]$FilePath, [string[]]$Arguments, [string]$Name) {
    $output = & $FilePath @Arguments 2>&1
    $code = $LASTEXITCODE
    $text = ($output | Out-String).TrimEnd()
    if ($code -ne 0) {
        throw "$Name exited $code`n$text"
    }
    return $text
}

function Assert-Text([string]$Text, [string[]]$Patterns, [string]$Name) {
    foreach ($pattern in $Patterns) {
        if ($Text -notmatch [regex]::Escape($pattern)) {
            Stop-Case "$Name missing '$pattern'`n$Text"
        }
    }
}

function Assert-Metric([string]$Text, [string]$Metric, [long]$Minimum, [long]$Maximum, [string]$Name) {
    $pattern = "(?<![A-Za-z0-9_])$([regex]::Escape($Metric))=(\d+)"
    if ($Text -notmatch $pattern) {
        Stop-Case "$Name missing metric '$Metric'`n$Text"
    }
    $value = [long]$Matches[1]
    if ($value -lt $Minimum -or $value -gt $Maximum) {
        Stop-Case "$Name metric $Metric=$value outside [$Minimum, $Maximum]"
    }
    Write-Log "PASS metric $Name $Metric=$value range=[$Minimum,$Maximum]"
}

function Assert-NoResourceLeak([string]$Text, [string]$Name) {
    Assert-Text $Text @('resource-live live=0 leaked=0') $Name
}

function Invoke-Smoke([string]$Name, [string]$Backend, [string[]]$Extra, [string[]]$Patterns, [string]$ExpectedHash) {
    if ($Backend -eq 'vulkan' -and $SkipVulkan) {
        Write-Log "SKIP $Name backend=vulkan"
        return @{ Text = ''; Hash = '' }
    }
    $png = Join-Path $reportDir "$Name.png"
    $attempts = if ($Backend -eq 'vulkan') { 4 } else { 1 }
    for ($attempt = 1; $attempt -le $attempts; $attempt++) {
        try {
            if (Test-Path -LiteralPath $png) {
                Remove-Item -LiteralPath $png -Force
            }
            $arguments = @('--mode=ecs', "--backend=$Backend", "--screenshot=$png") + $Extra
            $text = Invoke-Process $script:exe $arguments $Name
            Assert-Text $text $Patterns $Name
            Assert-NoResourceLeak $text $Name
            if (-not (Test-Path -LiteralPath $png)) {
                Stop-Case "$Name did not write $png`n$text"
            }
            $hash = (Get-FileHash -LiteralPath $png -Algorithm SHA256).Hash
            if ($ExpectedHash -and $hash -ne $ExpectedHash) {
                Stop-Case "$Name hash $hash != $ExpectedHash`n$text"
            }
            Write-Log "PASS $Name backend=$Backend hash=$hash"
            return @{ Text = $text; Hash = $hash }
        }
        catch {
            $message = $_.Exception.Message
            if ($Backend -eq 'vulkan' -and $attempt -lt $attempts -and
                ($message -match 'VK_ERROR_DEVICE_LOST' -or $message -match 'exited -')) {
                Write-Log "RETRY $Name backend=vulkan transient Vulkan failure attempt=$attempt"
                Start-Sleep -Seconds 5
                continue
            }
            throw
        }
    }
}

function Invoke-SmokeText([string]$Name, [string]$Backend, [string[]]$Extra, [string[]]$Patterns) {
    if ($Backend -eq 'vulkan' -and $SkipVulkan) {
        Write-Log "SKIP $Name backend=vulkan"
        return ''
    }
    $attempts = if ($Backend -eq 'vulkan') { 4 } else { 1 }
    for ($attempt = 1; $attempt -le $attempts; $attempt++) {
        try {
            $arguments = @('--mode=ecs', "--backend=$Backend") + $Extra
            $text = Invoke-Process $script:exe $arguments $Name
            Assert-Text $text $Patterns $Name
            Assert-NoResourceLeak $text $Name
            Write-Log "PASS $Name backend=$Backend"
            return $text
        }
        catch {
            $message = $_.Exception.Message
            if ($Backend -eq 'vulkan' -and $attempt -lt $attempts -and
                ($message -match 'VK_ERROR_DEVICE_LOST' -or $message -match 'exited -')) {
                Write-Log "RETRY $Name backend=vulkan transient Vulkan failure attempt=$attempt"
                Start-Sleep -Seconds 5
                continue
            }
            throw
        }
    }
}

Push-Location $root
try {
    New-Item -ItemType Directory -Force -Path $reportDir | Out-Null
    if (-not $BuildPreset) {
        $BuildPreset = "vs2022-local-$($Configuration.ToLowerInvariant())"
    }
    $script:exe = Join-Path $root "build/vs2022/tools/$Configuration/ecs_render_smoke.exe"
    Write-Log "ECS graphics regression configuration=$Configuration preset=$BuildPreset"

    if (-not (Test-Path -LiteralPath $script:exe)) {
        Stop-Case "smoke executable not found: $script:exe"
    }

    if (-not $SkipBuild) {
        Invoke-Process 'cmake' @('--build', '--preset', $BuildPreset) 'build' | Out-Null
        Write-Log "PASS build preset=$BuildPreset"
    }

    Invoke-Process 'ctest' @('--preset', $BuildPreset, '--output-on-failure') 'ctest' | Out-Null
    Write-Log "PASS ctest preset=$BuildPreset"
    Invoke-Process 'py' @('-3', 'renderer/tools/idl_gen.py', '--root', 'renderer', '--check') 'idl-check' | Out-Null
    Write-Log 'PASS idl-check'
    Invoke-Process 'py' @('-3', 'renderer/tools/shader_build.py', '--root', 'renderer', '--check') 'shader-manifest' | Out-Null
    Write-Log 'PASS shader-manifest'

    if ($ShaderBuild) {
        Invoke-Process 'py' @('-3', 'renderer/tools/shader_build.py', '--root', 'renderer', '--shaderc', $Shaderc, '--bgfx-src', $BgfxSource, '--jobs', '2') 'shader-build' | Out-Null
        Write-Log 'PASS shader-build'
    } else {
        Write-Log 'SKIP shader-build (pass -ShaderBuild for the full manifest build)'
    }

    Invoke-Smoke 'frozen-static-1000-d3d11' 'd3d11' @('--frames=3', '--static=1000', '--freeze-static') @('frozen static entities: 1000') '1975C049A0EFDFC8D4CF252B53E1C00B906A7B857524494281A17FFE589707E6' | Out-Null
    Invoke-Smoke 'frozen-static-1000-vulkan' 'vulkan' @('--frames=3', '--static=1000', '--freeze-static') @('frozen static entities: 1000') '1975C049A0EFDFC8D4CF252B53E1C00B906A7B857524494281A17FFE589707E6' | Out-Null
    Invoke-Smoke 'frozen-default-d3d11' 'd3d11' @('--frames=3', '--freeze-static') @('frozen static entities: 3') '49E96902A514777DB3F15C4E8F1CAE6F050D9DD25C3CC45D628433F1A56BE45F' | Out-Null
    Invoke-Smoke 'lit-forward-d3d11' 'd3d11' @('--frames=5') @() '49E96902A514777DB3F15C4E8F1CAE6F050D9DD25C3CC45D628433F1A56BE45F' | Out-Null
    Invoke-Smoke 'lit-transparent-d3d11' 'd3d11' @('--frames=5', '--transparent') @('ecs_transparent=3') '677667A7F8DC90F369E63AE50DEB06A4FBB38C771F30F3BE275D1AC801733B71' | Out-Null
    Invoke-Smoke 'lit-normal-mask-alpha-d3d11' 'd3d11' @('--frames=5', '--normal-map', '--mask-map', '--alpha-clip') @() 'EB1646D3CC7EB5EA7F2D1B00D873D60C0F1DD0853660EE62F7BECDC1AC39C575' | Out-Null
    Invoke-Smoke 'lit-double-sided-d3d11' 'd3d11' @('--frames=5', '--double-sided') @() '5B8474E5C122DD2F2641AE893FFF47A98D3B0E09564EA1A037D5C46EE6E1FEB5' | Out-Null
    Invoke-Smoke 'skin-cpu-d3d11' 'd3d11' @('--width=320', '--height=180', '--frames=3', '--skin', '--skin-cpu') @('skin_compute=1', 'skin_dispatches=0') '8B0C3173D1AB44BA57FBC1A0463671BD8CC0197BC9DA88463981838D063F45F6' | Out-Null
    Invoke-Smoke 'skin-morph-cpu-d3d11' 'd3d11' @('--width=320', '--height=180', '--frames=3', '--skin-morph', '--skin-cpu') @('skin_compute=1', 'skin_dispatches=0') '8BF8F9F76E4DEFD8223FA28EE6C0C67D831107ADD6174243B831F45E005E23C3' | Out-Null
    Invoke-Smoke 'skin-cpu-vulkan' 'vulkan' @('--width=320', '--height=180', '--frames=3', '--skin', '--skin-cpu') @('skin_compute=1', 'skin_dispatches=0') '8B0C3173D1AB44BA57FBC1A0463671BD8CC0197BC9DA88463981838D063F45F6' | Out-Null
    Invoke-Smoke 'skin-morph-cpu-vulkan' 'vulkan' @('--width=320', '--height=180', '--frames=3', '--skin-morph', '--skin-cpu') @('skin_compute=1', 'skin_dispatches=0') '8BF8F9F76E4DEFD8223FA28EE6C0C67D831107ADD6174243B831F45E005E23C3' | Out-Null
    Invoke-Smoke 'skin-sparse-d3d11' 'd3d11' @('--width=320', '--height=180', '--frames=3', '--skin-sparse') @('skin_compute=1', 'skin_dispatches=1') '628C0DBA5FE4CAA475AAD3FA4F53386F9074164848516DA01343DD6E48036FC2' | Out-Null
    Invoke-Smoke 'skin-sparse-cpu-d3d11' 'd3d11' @('--width=320', '--height=180', '--frames=3', '--skin-sparse', '--skin-cpu') @('skin_compute=1', 'skin_dispatches=0') '628C0DBA5FE4CAA475AAD3FA4F53386F9074164848516DA01343DD6E48036FC2' | Out-Null
    Invoke-Smoke 'skin-sparse-vulkan' 'vulkan' @('--width=320', '--height=180', '--frames=3', '--skin-sparse') @('skin_compute=1', 'skin_dispatches=1') '628C0DBA5FE4CAA475AAD3FA4F53386F9074164848516DA01343DD6E48036FC2' | Out-Null
    Invoke-Smoke 'skin-sparse-cpu-vulkan' 'vulkan' @('--width=320', '--height=180', '--frames=3', '--skin-sparse', '--skin-cpu') @('skin_compute=1', 'skin_dispatches=0') '628C0DBA5FE4CAA475AAD3FA4F53386F9074164848516DA01343DD6E48036FC2' | Out-Null
    Invoke-Smoke 'skin-sparse-morph-d3d11' 'd3d11' @('--width=320', '--height=180', '--frames=3', '--skin-sparse', '--skin-morph') @('skin_compute=1', 'skin_dispatches=1') 'E9CD57A41A5EECE1CFEDA499DB30C2AD124664AE9E5A0844A954676FD4C9E7FD' | Out-Null
    Invoke-Smoke 'skin-sparse-morph-cpu-d3d11' 'd3d11' @('--width=320', '--height=180', '--frames=3', '--skin-sparse', '--skin-morph', '--skin-cpu') @('skin_compute=1', 'skin_dispatches=0') 'E9CD57A41A5EECE1CFEDA499DB30C2AD124664AE9E5A0844A954676FD4C9E7FD' | Out-Null
    Invoke-Smoke 'skin-sparse-12-d3d11' 'd3d11' @('--width=320', '--height=180', '--frames=3', '--skin-sparse-12') @('skin_compute=1', 'skin_dispatches=1', 'skin_bounds=0') '681119D6EABBE277101FBB34E8EEFC2996B3D1A00EF2E23F0CA13652E80430FA' | Out-Null
    Invoke-Smoke 'skin-sparse-12-cpu-d3d11' 'd3d11' @('--width=320', '--height=180', '--frames=3', '--skin-sparse-12', '--skin-cpu') @('skin_compute=1', 'skin_dispatches=0') '681119D6EABBE277101FBB34E8EEFC2996B3D1A00EF2E23F0CA13652E80430FA' | Out-Null
    Invoke-Smoke 'skin-sparse-12-vulkan' 'vulkan' @('--width=320', '--height=180', '--frames=3', '--skin-sparse-12') @('skin_compute=1', 'skin_dispatches=1') '681119D6EABBE277101FBB34E8EEFC2996B3D1A00EF2E23F0CA13652E80430FA' | Out-Null
    Invoke-SmokeText 'skin-sparse-1000' 'd3d11' @('--skin-sparse', '--skin-instances=1000') @('instances=1000', 'skin_dispatches=1') | Out-Null
    Invoke-SmokeText 'skin-bounds-static-cull' 'd3d11' @('--width=320', '--height=180', '--frames=3', '--skin-bounds-test') @('visible_instances=0', 'skin_bounds=0') | Out-Null
    Invoke-Smoke 'skin-bounds-d3d11' 'd3d11' @('--width=320', '--height=180', '--frames=3', '--skin-bounds-test', '--skin-bounds') @('visible_instances=3', 'skin_dispatches=1', 'skin_bounds=3') '9B69A19D8E8E7913C7117C5CADF5970F6EC1948A07815EFF0877B1AE5F01783D' | Out-Null
    Invoke-Smoke 'skin-bounds-cpu-d3d11' 'd3d11' @('--width=320', '--height=180', '--frames=3', '--skin-bounds-test', '--skin-bounds', '--skin-cpu') @('visible_instances=3', 'skin_dispatches=0', 'skin_bounds=3') '9B69A19D8E8E7913C7117C5CADF5970F6EC1948A07815EFF0877B1AE5F01783D' | Out-Null
    Invoke-Smoke 'skin-bounds-vulkan' 'vulkan' @('--width=320', '--height=180', '--frames=3', '--skin-bounds-test', '--skin-bounds') @('visible_instances=3', 'skin_dispatches=1', 'skin_bounds=3') '9B69A19D8E8E7913C7117C5CADF5970F6EC1948A07815EFF0877B1AE5F01783D' | Out-Null
    Invoke-Smoke 'skin-pick-d3d11' 'd3d11' @('--width=320', '--height=180', '--frames=8', '--skin-bounds-test', '--skin-bounds', '--pick=0.5,0.4') @('selection: slot=1', 'visible_instances=3') '8ED819B7B8835D0EDF46655F275F7A10B623DAC86F0B2822DFE56A246C42004A' | Out-Null
    Invoke-Smoke 'skin-pick-cpu-d3d11' 'd3d11' @('--width=320', '--height=180', '--frames=8', '--skin-bounds-test', '--skin-bounds', '--skin-cpu', '--pick=0.5,0.4') @('selection: slot=1', 'skin_dispatches=0') '8ED819B7B8835D0EDF46655F275F7A10B623DAC86F0B2822DFE56A246C42004A' | Out-Null
    Invoke-Smoke 'skin-pick-vulkan' 'vulkan' @('--width=320', '--height=180', '--frames=8', '--skin-bounds-test', '--skin-bounds', '--pick=0.5,0.4') @('selection: slot=1', 'visible_instances=3') '8ED819B7B8835D0EDF46655F275F7A10B623DAC86F0B2822DFE56A246C42004A' | Out-Null
    Invoke-Smoke 'skin-pick-entity-include-d3d11' 'd3d11' @('--width=320', '--height=180', '--frames=8', '--skin-bounds-test', '--skin-bounds', '--pick=0.5,0.4', '--pick-include-entity=1') @('selection: slot=1', 'visible_instances=3') '8ED819B7B8835D0EDF46655F275F7A10B623DAC86F0B2822DFE56A246C42004A' | Out-Null
    Invoke-Smoke 'skin-pick-entity-exclude-d3d11' 'd3d11' @('--width=320', '--height=180', '--frames=8', '--skin-bounds-test', '--skin-bounds', '--pick=0.5,0.4', '--pick-exclude-entity=1') @('selection: none', 'visible_instances=3') | Out-Null
    Invoke-Smoke 'skin-outline-d3d11' 'd3d11' @('--width=320', '--height=180', '--frames=8', '--skin-bounds-test', '--skin-bounds', '--select=1') @('selection: slot=1', 'skin_bounds=3') '701160A805E41E4D59F998D74300DE03B03BD9199F864D79D37D7F0C8EBA5CFA' | Out-Null
    Invoke-Smoke 'skin-outline-cpu-d3d11' 'd3d11' @('--width=320', '--height=180', '--frames=8', '--skin-bounds-test', '--skin-bounds', '--skin-cpu', '--select=1') @('selection: slot=1', 'skin_dispatches=0') '701160A805E41E4D59F998D74300DE03B03BD9199F864D79D37D7F0C8EBA5CFA' | Out-Null
    Invoke-Smoke 'skin-outline-vulkan' 'vulkan' @('--width=320', '--height=180', '--frames=8', '--skin-bounds-test', '--skin-bounds', '--select=1') @('selection: slot=1', 'skin_bounds=3') 'C1135581A30B30F972ED7C15D88EAF05D0AF1E1844D2CF53740DEB425F0D42A0' | Out-Null
    Invoke-SmokeText 'box-pick-d3d11' 'd3d11' @('--width=320', '--height=180', '--frames=8', '--pick-box=0,0,1,1') @('box_selection: count=3 slots=0,1,2', 'selection: slot=0') | Out-Null
    Invoke-SmokeText 'box-pick-vulkan' 'vulkan' @('--width=320', '--height=180', '--frames=8', '--pick-box=0,0,1,1') @('box_selection: count=3 slots=0,1,2', 'selection: slot=0') | Out-Null
    Invoke-SmokeText 'box-pick-filter-d3d11' 'd3d11' @('--width=320', '--height=180', '--frames=8', '--pick-box=0,0,1,1', '--pick-include=1') @('box_selection: count=1 slots=1', 'selection: slot=1') | Out-Null
    Invoke-SmokeText 'box-pick-empty-d3d11' 'd3d11' @('--width=320', '--height=180', '--frames=8', '--pick-box=0,0,0.01,0.01') @('box_selection: count=0 slots=', 'selection: none') | Out-Null
    Invoke-SmokeText 'picking-empty-include-d3d11' 'd3d11' @('--width=320', '--height=180', '--frames=8', '--pick=0.5,0.5', '--pick-include-entity=empty') @('selection: slot=1') | Out-Null
    Invoke-Smoke 'outline-empty-include-d3d11' 'd3d11' @('--width=320', '--height=180', '--frames=8', '--select=1', '--pick-include-entity=empty') @('selection: slot=1') '41CB8C00C5355FD057727645101FD9B05BB8847CB802D3EF5F7671771BBAA215' | Out-Null
    Invoke-SmokeText 'alpha-clip-pick-d3d11' 'd3d11' @('--width=320', '--height=180', '--frames=8', '--alpha-clip', '--pick=0.5,0.5') @('selection: slot=1') | Out-Null
    Invoke-SmokeText 'alpha-clip-pick-cutout-d3d11' 'd3d11' @('--width=320', '--height=180', '--frames=8', '--alpha-clip', '--alpha-clip-alpha=0.25', '--pick=0.5,0.5') @('selection: none') | Out-Null
    Invoke-SmokeText 'alpha-clip-texture-pick-cutout-d3d11' 'd3d11' @('--width=320', '--height=180', '--frames=8', '--alpha-clip', '--alpha-clip-transparent-texture', '--pick=0.5,0.5') @('selection: none') | Out-Null
    Invoke-SmokeText 'alpha-clip-pick-vulkan' 'vulkan' @('--width=320', '--height=180', '--frames=8', '--alpha-clip', '--pick=0.5,0.5') @('selection: slot=1') | Out-Null
    Invoke-SmokeText 'alpha-clip-pick-cutout-vulkan' 'vulkan' @('--width=320', '--height=180', '--frames=8', '--alpha-clip', '--alpha-clip-alpha=0.25', '--pick=0.5,0.5') @('selection: none') | Out-Null
    Invoke-SmokeText 'alpha-clip-properties-box-d3d11' 'd3d11' @('--width=320', '--height=180', '--frames=8', '--alpha-clip', '--material-properties', '--pick-box=0,0,1,1') @('box_selection: count=1 slots=1', 'selection: slot=1') | Out-Null
    Invoke-SmokeText 'alpha-clip-properties-box-vulkan' 'vulkan' @('--width=320', '--height=180', '--frames=8', '--alpha-clip', '--material-properties', '--pick-box=0,0,1,1') @('box_selection: count=1 slots=1', 'selection: slot=1') | Out-Null
    Invoke-SmokeText 'pick-instanced-d3d11' 'd3d11' @('--width=320', '--height=180', '--frames=8', '--pick=0.5,0.5', '--pick-instancing') @('pick_draws: instanced=1 instances=3 fallback=0', 'selection: slot=1') | Out-Null
    Invoke-SmokeText 'pick-instanced-vulkan' 'vulkan' @('--width=320', '--height=180', '--frames=8', '--pick=0.5,0.5', '--pick-instancing') @('pick_draws: instanced=1 instances=3 fallback=0', 'selection: slot=1') | Out-Null
    Invoke-SmokeText 'box-pick-instanced-d3d11' 'd3d11' @('--width=320', '--height=180', '--frames=8', '--pick-box=0,0,1,1', '--pick-instancing') @('box_selection: count=3 slots=0,1,2', 'pick_draws: instanced=1 instances=3 fallback=0') | Out-Null
    Invoke-SmokeText 'alpha-clip-instanced-d3d11' 'd3d11' @('--width=320', '--height=180', '--frames=8', '--alpha-clip', '--pick=0.5,0.5', '--pick-instancing') @('pick_draws: instanced=1 instances=3 fallback=0', 'selection: slot=1') | Out-Null
    Invoke-SmokeText 'alpha-clip-texture-instanced-d3d11' 'd3d11' @('--width=320', '--height=180', '--frames=8', '--alpha-clip', '--alpha-clip-transparent-texture', '--pick=0.5,0.5', '--pick-instancing') @('pick_draws: instanced=1 instances=3 fallback=0', 'selection: none') | Out-Null
    Invoke-SmokeText 'alpha-clip-texture-instanced-vulkan' 'vulkan' @('--width=320', '--height=180', '--frames=8', '--alpha-clip', '--alpha-clip-transparent-texture', '--pick=0.5,0.5', '--pick-instancing') @('pick_draws: instanced=1 instances=3 fallback=0', 'selection: none') | Out-Null
    Invoke-SmokeText 'alpha-clip-cutout-instanced-vulkan' 'vulkan' @('--width=320', '--height=180', '--frames=8', '--alpha-clip', '--alpha-clip-alpha=0.25', '--pick=0.5,0.5', '--pick-instancing') @('pick_draws: instanced=1 instances=3 fallback=0', 'selection: none') | Out-Null
    Invoke-SmokeText 'skin-pick-instanced-fallback-d3d11' 'd3d11' @('--width=320', '--height=180', '--frames=8', '--skin-bounds-test', '--skin-bounds', '--pick=0.5,0.4', '--pick-instancing') @('pick_draws: instanced=0 instances=0 fallback=3', 'selection: slot=1') | Out-Null
    Invoke-Smoke 'probe-volume-d3d11' 'd3d11' @('--width=320', '--height=180', '--frames=5', '--probe=volume') @('probe_volume volumes=1 probes=8') '6D08455353D9541FDE0384BA525DEE6076DB10E45C62B1414A9EF98AF9B87DC1' | Out-Null
    Invoke-Smoke 'probe-volume-vulkan' 'vulkan' @('--width=320', '--height=180', '--frames=5', '--probe=volume') @('probe_volume volumes=1 probes=8') '6D08455353D9541FDE0384BA525DEE6076DB10E45C62B1414A9EF98AF9B87DC1' | Out-Null
    Invoke-SmokeText 'stream-switch-1m-d3d11' 'd3d11' @('--width=320', '--height=180', '--frames=3', '--stream-test=1000000') @('stream_switch chunks=2 instances=1000000 live_slots=1000000 batch_live=1000000', 'stream_assets leases=2 mesh_refs=2 material_refs=2', 'stream_cleanup entities=0 live_slots=0', 'stream_cleanup_assets leases=0 mesh_refs=1 material_refs=1') | Out-Null
    Invoke-SmokeText 'stream-switch-1m-vulkan' 'vulkan' @('--width=320', '--height=180', '--frames=3', '--stream-test=1000000') @('stream_switch chunks=2 instances=1000000 live_slots=1000000 batch_live=1000000', 'stream_assets leases=2 mesh_refs=2 material_refs=2', 'stream_cleanup entities=0 live_slots=0', 'stream_cleanup_assets leases=0 mesh_refs=1 material_refs=1') | Out-Null
    Invoke-SmokeText 'stream-pack-d3d11' 'd3d11' @('--width=320', '--height=180', '--frames=4', '--stream-pack-test=1000') @('stream_cleanup_gpu mesh_uploads=2 mesh_releases=2 material_releases=2 texture_releases=2', 'stream_cleanup_assets leases=0 mesh_refs=1 material_refs=1') | Out-Null
    Invoke-SmokeText 'stream-pack-vulkan' 'vulkan' @('--width=320', '--height=180', '--frames=4', '--stream-pack-test=1000') @('stream_cleanup_gpu mesh_uploads=2 mesh_releases=2 material_releases=2 texture_releases=2', 'stream_cleanup_assets leases=0 mesh_refs=1 material_refs=1') | Out-Null
    Invoke-SmokeText 'stream-lightmap-d3d11' 'd3d11' @('--width=320', '--height=180', '--frames=4', '--stream-test=1000', '--stream-lightmap') @('stream_lightmap chunks=1 color_layers=1', 'stream_cleanup_lightmaps color_layers=0') | Out-Null
    Invoke-SmokeText 'stream-lightmap-vulkan' 'vulkan' @('--width=320', '--height=180', '--frames=4', '--stream-test=1000', '--stream-lightmap') @('stream_lightmap chunks=1 color_layers=1', 'stream_cleanup_lightmaps color_layers=0') | Out-Null
    Invoke-SmokeText 'frozen-dynamic' 'd3d11' @('--frames=8', '--static=200', '--dynamic=100', '--freeze-static', '--shadows') @('frozen static entities: 201', 'dynamic_updates=7', 'ecs_gpu_compaction=1', 'ecs_indirect=1') | Out-Null

    Invoke-Smoke 'material-baseline-d3d11' 'd3d11' @('--width=320', '--height=180', '--frames=5') @('ecs_batches=1') '41CB8C00C5355FD057727645101FD9B05BB8847CB802D3EF5F7671771BBAA215' | Out-Null
    Invoke-Smoke 'material-baseline-vulkan' 'vulkan' @('--width=320', '--height=180', '--frames=5') @('ecs_batches=1') '41CB8C00C5355FD057727645101FD9B05BB8847CB802D3EF5F7671771BBAA215' | Out-Null
    Invoke-Smoke 'material-clear-d3d11' 'd3d11' @('--width=320', '--height=180', '--frames=5', '--material-overrides=config/material_overrides_mixed.json', '--material-overrides-clear') @('cleared material overrides from 3 entities', 'ecs_batches=1') '41CB8C00C5355FD057727645101FD9B05BB8847CB802D3EF5F7671771BBAA215' | Out-Null
    Invoke-Smoke 'material-clear-vulkan' 'vulkan' @('--width=320', '--height=180', '--frames=5', '--material-overrides=config/material_overrides_mixed.json', '--material-overrides-clear') @('cleared material overrides from 3 entities', 'ecs_batches=1') '41CB8C00C5355FD057727645101FD9B05BB8847CB802D3EF5F7671771BBAA215' | Out-Null
    Invoke-Smoke 'material-mixed-d3d11' 'd3d11' @('--frames=5', '--material-overrides=config/material_overrides_mixed.json') @('loaded 3 material overrides', 'ecs_batches=3') 'B3217CB95B93235BE98E8421523C7FAC5346E63D8F5CE6559C402B93AE8A87A9' | Out-Null
    Invoke-Smoke 'material-mixed-vulkan' 'vulkan' @('--frames=5', '--material-overrides=config/material_overrides_mixed.json') @('loaded 3 material overrides', 'ecs_batches=3') 'B3217CB95B93235BE98E8421523C7FAC5346E63D8F5CE6559C402B93AE8A87A9' | Out-Null
    Invoke-Smoke 'material-mixed-runtime-d3d11' 'd3d11' @('--frames=5', '--material-overrides=config/material_overrides_mixed.json', '--material-overrides-runtime') @('reapplied 3 material overrides', 'ecs_batches=3') 'B3217CB95B93235BE98E8421523C7FAC5346E63D8F5CE6559C402B93AE8A87A9' | Out-Null
    Invoke-Smoke 'material-mixed-runtime-vulkan' 'vulkan' @('--frames=5', '--material-overrides=config/material_overrides_mixed.json', '--material-overrides-runtime') @('reapplied 3 material overrides', 'ecs_batches=3') 'B3217CB95B93235BE98E8421523C7FAC5346E63D8F5CE6559C402B93AE8A87A9' | Out-Null
    Invoke-Smoke 'material-runtime-d3d11' 'd3d11' @('--frames=5', '--material-overrides=config/material_overrides.json', '--material-overrides-runtime') @('reapplied 3 material overrides') 'C12BB18809171804B0D69F5690561606825B25D775E3D62A71DEABD0E63CEA04' | Out-Null
    Invoke-Smoke 'material-deferred-d3d11' 'd3d11' @('--frames=5', '--deferred', '--material-overrides=config/material_overrides.json', '--material-overrides-runtime') @('reapplied 3 material overrides', 'deferred_active=1') 'B7A2006009676DFD1D7D4CC2A136DA7ACE235854D7A7249FC2D7F875469B38C8' | Out-Null
    Invoke-Smoke 'material-static1000-runtime-d3d11' 'd3d11' @('--frames=5', '--static=1000', '--material-overrides=config/material_overrides_mixed.json', '--material-overrides-runtime') @('reapplied 3 material overrides', 'ecs_batches=3') 'E60ECB13B9290A7FF4570ABF9DC0624B48F13FEF9F36A4A18BD3F5FDFEF9CF92' | Out-Null
    Invoke-Smoke 'material-static1000-runtime-vulkan' 'vulkan' @('--frames=5', '--static=1000', '--material-overrides=config/material_overrides_mixed.json', '--material-overrides-runtime') @('reapplied 3 material overrides', 'ecs_batches=3') 'E60ECB13B9290A7FF4570ABF9DC0624B48F13FEF9F36A4A18BD3F5FDFEF9CF92' | Out-Null

    $multiViewArgs = @('--width=320', '--height=180', '--frames=3', '--punctual-shadow', '--probe=blend')
    Invoke-Smoke 'multi-view-d3d11' 'd3d11' ($multiViewArgs + '--multi-view') @('multi-view views=17', 'uniform_split_views=17', 'per_instance_split_views=0') 'FC51DA1F4E5B8A55C045B6CE083D174BB5591B42B077899E367DE5CCAF80CEF7' | Out-Null
    Invoke-Smoke 'multi-view-vulkan' 'vulkan' ($multiViewArgs + '--multi-view') @('multi-view views=17', 'uniform_split_views=17', 'per_instance_split_views=0') '96C9DF6B009AD78BDABA26744EA7D67049942A40BB7CC1C4554A000AA8BA8350' | Out-Null
    Invoke-Smoke 'multi-view-off-d3d11' 'd3d11' $multiViewArgs @() 'FC51DA1F4E5B8A55C045B6CE083D174BB5591B42B077899E367DE5CCAF80CEF7' | Out-Null
    Invoke-Smoke 'multi-view-off-vulkan' 'vulkan' $multiViewArgs @() '96C9DF6B009AD78BDABA26744EA7D67049942A40BB7CC1C4554A000AA8BA8350' | Out-Null
    Invoke-SmokeText 'multi-view-default' 'd3d11' @('--frames=1', '--multi-view') @('multi-view views=7', 'visible=9', 'uniform_split_views=7') | Out-Null
    Invoke-SmokeText 'multi-view-frozen' 'd3d11' @('--width=320', '--height=180', '--frames=3', '--static=1000', '--freeze-static', '--punctual-shadow', '--probe=blend', '--multi-view') @('multi-view views=17', 'visible=5817', 'uniform_split_views=17') | Out-Null

    $commandArgs = @('--width=320', '--height=180', '--frames=3', '--static=1000', '--shadows')
    Invoke-Smoke 'command-path-d3d11' 'd3d11' $commandArgs @('command_path=1', 'ecs_gpu_compaction=1', 'ecs_indirect=1') 'E060F7601E4D2EA8CF2F60D47404216291554E78327A5F88E8F12C6B8E4F5ADA' | Out-Null
    Invoke-Smoke 'fallback-path-d3d11' 'd3d11' ($commandArgs + '--no-command-path') @('command_path=0') 'E060F7601E4D2EA8CF2F60D47404216291554E78327A5F88E8F12C6B8E4F5ADA' | Out-Null

    if (-not $SkipBench) {
        $benchText = Invoke-SmokeText 'bench-multi-view-1m' 'd3d11' @('--width=320', '--height=180', '--frames=1', '--ecs-bench', '--punctual-shadow', '--probe=blend', '--multi-view-bench') @('multi-view views=17', 'uniform_split_views=17', 'visible_commands=570326', 'draw_commands=962', 'ranges=20', 'ecs_gpu_compaction=1', 'ecs_indirect=1')
        Assert-Metric $benchText 'store_physical' 1 805306368 'bench-multi-view-1m'
        Assert-Metric $benchText 'batch_gpu_bytes' 1 402653184 'bench-multi-view-1m'
        Assert-Metric $benchText 'gpu_memory' 1 2147483648 'bench-multi-view-1m'
        Assert-Metric $benchText 'rt_memory' 0 536870912 'bench-multi-view-1m'
        Invoke-SmokeText 'bench-cull-1m' 'd3d11' @('--width=320', '--height=180', '--frames=1', '--ecs-bench', '--cull-bench') @('cull-bench instances=1000000 splits=4', 'visible=99200', 'draw_commands=100', 'ecs_gpu_compaction=1', 'ecs_indirect=1') | Out-Null
    } else {
        Write-Log 'SKIP 1M benchmarks'
    }

    Write-Log 'ECS graphics regression PASSED'
    [IO.File]::WriteAllLines((Join-Path $root $ReportPath), $script:logLines)
    exit 0
}
catch {
    Write-Log "ECS graphics regression FAILED: $($_.Exception.Message)"
    [IO.File]::WriteAllLines((Join-Path $root $ReportPath), $script:logLines)
    exit 1
}
finally {
    Pop-Location
}

