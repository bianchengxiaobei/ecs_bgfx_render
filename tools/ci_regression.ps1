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
    $previousErrorAction = $ErrorActionPreference
    $nativePreference = $null
    if (Get-Variable -Name PSNativeCommandUseErrorActionPreference -ErrorAction SilentlyContinue) {
        $nativePreference = $PSNativeCommandUseErrorActionPreference
        $PSNativeCommandUseErrorActionPreference = $false
    }
    try {
        $ErrorActionPreference = 'Continue'
        $output = & $FilePath @Arguments 2>&1
        $code = $LASTEXITCODE
    }
    finally {
        $ErrorActionPreference = $previousErrorAction
        if ($null -ne $nativePreference) {
            $PSNativeCommandUseErrorActionPreference = $nativePreference
        }
    }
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
            Write-Log "FAIL $Name backend=$Backend`: $message"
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
    Invoke-Smoke 'lightmap-alpha-clip-d3d11' 'd3d11' @('--width=320', '--height=180', '--frames=5', '--lightmap', '--alpha-clip', '--alpha-clip-alpha=0.25') @() '6F69283EED6408239CC3B0388386E93AB2E14694DDC574711BFFCEE6AED12F93' | Out-Null
    Invoke-Smoke 'lightmap-alpha-clip-vulkan' 'vulkan' @('--width=320', '--height=180', '--frames=5', '--lightmap', '--alpha-clip', '--alpha-clip-alpha=0.25') @() '6F69283EED6408239CC3B0388386E93AB2E14694DDC574711BFFCEE6AED12F93' | Out-Null
    Invoke-Smoke 'lightmap-double-sided-d3d11' 'd3d11' @('--width=320', '--height=180', '--frames=5', '--lightmap', '--double-sided') @() 'D7F22C5FC9E1DAF9F9F17DF680BC20890383910379DD980BCD831E3E1E6BEF8B' | Out-Null
    Invoke-Smoke 'lightmap-double-sided-vulkan' 'vulkan' @('--width=320', '--height=180', '--frames=5', '--lightmap', '--double-sided') @() 'D7F22C5FC9E1DAF9F9F17DF680BC20890383910379DD980BCD831E3E1E6BEF8B' | Out-Null
    Invoke-Smoke 'lightmap-plane-generated-uv1-d3d11' 'd3d11' @('--width=320', '--height=180', '--frames=3', '--plane', '--lightmap') @() '0C4AEAB76BB7FCC9368C508647794E4C3D34E9851DB7D57D77E6358D24468B41' | Out-Null
    Invoke-Smoke 'lightmap-plane-generated-uv1-vulkan' 'vulkan' @('--width=320', '--height=180', '--frames=3', '--plane', '--lightmap') @() '0C4AEAB76BB7FCC9368C508647794E4C3D34E9851DB7D57D77E6358D24468B41' | Out-Null
    Invoke-Smoke 'lightmap-multiface-generated-uv1-d3d11' 'd3d11' @('--width=320', '--height=180', '--frames=3', '--lightmap', '--lightmap-no-uv1') @() 'EF8CD0429A379EBC206E2DA62F0AE827B37D458EC8F69ACA1BA2707494316F5B' | Out-Null
    Invoke-Smoke 'lightmap-multiface-generated-uv1-vulkan' 'vulkan' @('--width=320', '--height=180', '--frames=3', '--lightmap', '--lightmap-no-uv1') @() 'EF8CD0429A379EBC206E2DA62F0AE827B37D458EC8F69ACA1BA2707494316F5B' | Out-Null
    Invoke-Smoke 'lightmap-shadow-mask-d3d11' 'd3d11' @('--width=320', '--height=180', '--frames=3', '--shadows', '--lightmap-shadow-mask') @() '82A3DD0E49118414CD53D098475BA14357F45D18182772C85D8ACF310E95C24A' | Out-Null
    Invoke-Smoke 'lightmap-shadow-mask-vulkan' 'vulkan' @('--width=320', '--height=180', '--frames=3', '--shadows', '--lightmap-shadow-mask') @() '6A22EC67B1FED2C782BB87B1F9F6A7806E2A40D949C31B62554404A253F3FEA8' | Out-Null
    Invoke-Smoke 'lightmap-distance-shadow-mask-d3d11' 'd3d11' @('--width=320', '--height=180', '--frames=3', '--shadows', '--distance-shadow-mask') @() '6D98B4D9F46EEF50AA8B256E06E2C7814C8F3A2B397B8A7B572EB3B9FE39F3BC' | Out-Null
    Invoke-Smoke 'lightmap-distance-shadow-mask-vulkan' 'vulkan' @('--width=320', '--height=180', '--frames=3', '--shadows', '--distance-shadow-mask') @() 'D37C4C0C04B9497E95A51F0308E5BA8691896F1555CF64CC68FE0D968818A9C1' | Out-Null
    Invoke-Smoke 'lightmap-normal-map-d3d11' 'd3d11' @('--width=320', '--height=180', '--frames=3', '--lightmap', '--normal-map') @() '97B5B2233B2E3A8F6D623E3CB259C2160E31C22D375357A6DAE87D518D3155A5' | Out-Null
    Invoke-Smoke 'lightmap-normal-map-vulkan' 'vulkan' @('--width=320', '--height=180', '--frames=3', '--lightmap', '--normal-map') @() '97B5B2233B2E3A8F6D623E3CB259C2160E31C22D375357A6DAE87D518D3155A5' | Out-Null
    Invoke-Smoke 'lightmap-mask-map-d3d11' 'd3d11' @('--width=320', '--height=180', '--frames=3', '--lightmap', '--mask-map') @() '7EF542C024D2F905BD5B89623E189AB329B015C00F4846557B41B2DFDDA51702' | Out-Null
    Invoke-Smoke 'lightmap-mask-map-vulkan' 'vulkan' @('--width=320', '--height=180', '--frames=3', '--lightmap', '--mask-map') @() '24D4C2D0B4A19A1B9DAA8C56140B35D1A9B552F2C97624031342B1815FEE18B9' | Out-Null
    Invoke-Smoke 'lightmap-normal-mask-map-d3d11' 'd3d11' @('--width=320', '--height=180', '--frames=3', '--lightmap', '--normal-map', '--mask-map') @() 'BD1977D231B3009AC79F1557EDD65AD8DAA3D4D74D636F10CF343DC0A9161BEE' | Out-Null
    Invoke-Smoke 'lightmap-normal-mask-map-vulkan' 'vulkan' @('--width=320', '--height=180', '--frames=3', '--lightmap', '--normal-map', '--mask-map') @() 'BD1977D231B3009AC79F1557EDD65AD8DAA3D4D74D636F10CF343DC0A9161BEE' | Out-Null
    Invoke-Smoke 'lightmap-lod-fade-half-d3d11' 'd3d11' @('--width=320', '--height=180', '--frames=3', '--lightmap', '--lod-fade=0.5') @() '085C787E0D881352AB76110927F09C9A0A6BD64F8274103D2EE3ADC78E65D787' | Out-Null
    Invoke-Smoke 'lightmap-lod-fade-half-vulkan' 'vulkan' @('--width=320', '--height=180', '--frames=3', '--lightmap', '--lod-fade=0.5') @() '085C787E0D881352AB76110927F09C9A0A6BD64F8274103D2EE3ADC78E65D787' | Out-Null
    Invoke-Smoke 'basecolor-lod-fade-half-d3d11' 'd3d11' @('--width=320', '--height=180', '--frames=3', '--lod-fade-basecolor=0.5') @() '997310050AB5ED510BA101CAE18154B4DF4CB13715751E591D37399BDC9F6F59' | Out-Null
    Invoke-Smoke 'basecolor-lod-fade-half-vulkan' 'vulkan' @('--width=320', '--height=180', '--frames=3', '--lod-fade-basecolor=0.5') @() '997310050AB5ED510BA101CAE18154B4DF4CB13715751E591D37399BDC9F6F59' | Out-Null
    Invoke-Smoke 'deferred-lightmap-d3d11' 'd3d11' @('--width=320', '--height=180', '--frames=3', '--deferred', '--lightmap') @() '12B172F2B67DA3A98B2F1EE497E3D4CBBEECD6F0672696A905348658525BED71' | Out-Null
    Invoke-Smoke 'deferred-lightmap-vulkan' 'vulkan' @('--width=320', '--height=180', '--frames=3', '--deferred', '--lightmap') @() '12B172F2B67DA3A98B2F1EE497E3D4CBBEECD6F0672696A905348658525BED71' | Out-Null
    Invoke-Smoke 'deferred-lightmap-direction-d3d11' 'd3d11' @('--width=320', '--height=180', '--frames=3', '--deferred', '--lightmap-direction') @() '3FE35276101ACACDC837E727CC997691B9B195DB09D66F28227C05E6A75954D6' | Out-Null
    Invoke-Smoke 'deferred-lightmap-direction-vulkan' 'vulkan' @('--width=320', '--height=180', '--frames=3', '--deferred', '--lightmap-direction') @() '3FE35276101ACACDC837E727CC997691B9B195DB09D66F28227C05E6A75954D6' | Out-Null
    Invoke-Smoke 'lightmap-multi-d3d11' 'd3d11' @('--width=320', '--height=180', '--frames=3', '--lightmap-multi', '--shadows') @() '70BC50DD6CE4D263557EAAA20FE7C598C9245F119A5EC801C7C140BAE590D749' | Out-Null
    Invoke-Smoke 'lightmap-multi-vulkan' 'vulkan' @('--width=320', '--height=180', '--frames=3', '--lightmap-multi', '--shadows') @() 'DB2E6E2B720F22E37BF38C7575E9759AEC05C7FC75E4147D05F652E3EE44C90C' | Out-Null
    Invoke-Smoke 'lightmap-gpu-atlas-d3d11' 'd3d11' @('--width=320', '--height=180', '--frames=1', '--lightmap-atlas-test', '--lightmap-atlas') @('lightmap_atlas enabled=1 sets=3 atlases=1 layers=5 updates=0 updated_layers=0 skipped_layers=0 creates=1 texture_updates=0') 'E2AF28A5821E9C1BC5C75BC3EE53ABADBA546C983459F4F6D9CF5F6F500039F2' | Out-Null
    Invoke-Smoke 'lightmap-gpu-atlas-vulkan' 'vulkan' @('--width=320', '--height=180', '--frames=1', '--lightmap-atlas-test', '--lightmap-atlas') @('lightmap_atlas enabled=1 sets=3 atlases=1 layers=5 updates=0 updated_layers=0 skipped_layers=0 creates=1 texture_updates=0') 'E2AF28A5821E9C1BC5C75BC3EE53ABADBA546C983459F4F6D9CF5F6F500039F2' | Out-Null
    Invoke-SmokeText 'lightmap-gpu-atlas-update-d3d11' 'd3d11' @('--width=320', '--height=180', '--frames=3', '--lightmap-atlas-test', '--lightmap-atlas') @('lightmap_atlas enabled=1 sets=3 atlases=1 layers=5 updates=1 updated_layers=3 skipped_layers=2 creates=1 texture_updates=1', 'resource-live live=0 leaked=0') | Out-Null
    Invoke-SmokeText 'lightmap-gpu-atlas-update-vulkan' 'vulkan' @('--width=320', '--height=180', '--frames=3', '--lightmap-atlas-test', '--lightmap-atlas') @('lightmap_atlas enabled=1 sets=3 atlases=1 layers=5 updates=1 updated_layers=3 skipped_layers=2 creates=1 texture_updates=1', 'resource-live live=0 leaked=0') | Out-Null
    Invoke-Smoke 'deferred-lightmap-gpu-atlas-d3d11' 'd3d11' @('--width=320', '--height=180', '--frames=1', '--deferred', '--lightmap-atlas-test', '--lightmap-atlas') @('lightmap_atlas enabled=1 sets=3 atlases=1 layers=5 updates=0 updated_layers=0 skipped_layers=0 creates=1 texture_updates=0') '628F95B4DA636F0C6EE955303AC65BF6A6AEA6D873AEBB8225FE0F3D8F0DC6D8' | Out-Null
    Invoke-Smoke 'deferred-lightmap-gpu-atlas-vulkan' 'vulkan' @('--width=320', '--height=180', '--frames=1', '--deferred', '--lightmap-atlas-test', '--lightmap-atlas') @('lightmap_atlas enabled=1 sets=3 atlases=1 layers=5 updates=0 updated_layers=0 skipped_layers=0 creates=1 texture_updates=0') 'F5E146D071FE920632858FF4AF184F94F25B5330A7BD950EA2ECC82457554FF1' | Out-Null
    Invoke-SmokeText 'deferred-lightmap-gpu-atlas-update-d3d11' 'd3d11' @('--width=320', '--height=180', '--frames=3', '--deferred', '--lightmap-atlas-test', '--lightmap-atlas') @('lightmap_atlas enabled=1 sets=3 atlases=1 layers=5 updates=1 updated_layers=3 skipped_layers=2 creates=1 texture_updates=1', 'resource-live live=0 leaked=0') | Out-Null
    Invoke-SmokeText 'deferred-lightmap-gpu-atlas-update-vulkan' 'vulkan' @('--width=320', '--height=180', '--frames=3', '--deferred', '--lightmap-atlas-test', '--lightmap-atlas') @('lightmap_atlas enabled=1 sets=3 atlases=1 layers=5 updates=1 updated_layers=3 skipped_layers=2 creates=1 texture_updates=1', 'resource-live live=0 leaked=0') | Out-Null
    Invoke-SmokeText 'lightmap-gpu-atlas-reorder-d3d11' 'd3d11' @('--width=320', '--height=180', '--frames=3', '--lightmap-atlas-reorder-test', '--lightmap-atlas') @('lightmap_atlas enabled=1 sets=3 atlases=1 layers=5 updates=0 updated_layers=0 skipped_layers=0 creates=1 texture_updates=0', 'resource-live live=0 leaked=0') | Out-Null
    Invoke-SmokeText 'lightmap-gpu-atlas-reorder-vulkan' 'vulkan' @('--width=320', '--height=180', '--frames=3', '--lightmap-atlas-reorder-test', '--lightmap-atlas') @('lightmap_atlas enabled=1 sets=3 atlases=1 layers=5 updates=0 updated_layers=0 skipped_layers=0 creates=1 texture_updates=0', 'resource-live live=0 leaked=0') | Out-Null
    Invoke-SmokeText 'lightmap-gpu-atlas-alloc-d3d11' 'd3d11' @('--width=320', '--height=180', '--frames=3', '--lightmap-atlas-alloc-test', '--lightmap-atlas') @('lightmap_atlas enabled=1 sets=3 atlases=1 layers=5 updates=1 updated_layers=3 skipped_layers=2 creates=1 texture_updates=1', 'resource-live live=0 leaked=0') | Out-Null
    Invoke-SmokeText 'lightmap-gpu-atlas-alloc-vulkan' 'vulkan' @('--width=320', '--height=180', '--frames=3', '--lightmap-atlas-alloc-test', '--lightmap-atlas') @('lightmap_atlas enabled=1 sets=3 atlases=1 layers=5 updates=1 updated_layers=3 skipped_layers=2 creates=1 texture_updates=1', 'resource-live live=0 leaked=0') | Out-Null
    Invoke-SmokeText 'lightmap-gpu-atlas-compact-d3d11' 'd3d11' @('--width=320', '--height=180', '--frames=3', '--lightmap-atlas-compact-test', '--lightmap-atlas') @('lightmap_atlas enabled=1 sets=2 atlases=1 layers=5 updates=1 updated_layers=5 skipped_layers=0 creates=1 texture_updates=1', 'resource-live live=0 leaked=0') | Out-Null
    Invoke-SmokeText 'lightmap-gpu-atlas-compact-vulkan' 'vulkan' @('--width=320', '--height=180', '--frames=3', '--lightmap-atlas-compact-test', '--lightmap-atlas') @('lightmap_atlas enabled=1 sets=2 atlases=1 layers=5 updates=1 updated_layers=5 skipped_layers=0 creates=1 texture_updates=1', 'resource-live live=0 leaked=0') | Out-Null
    Invoke-SmokeText 'lightmap-gpu-atlas-grow-d3d11' 'd3d11' @('--width=320', '--height=180', '--frames=2', '--lightmap-atlas-grow-test', '--lightmap-atlas') @('lightmap_atlas enabled=1 sets=4 atlases=1 layers=8 updates=0 updated_layers=0 skipped_layers=0 creates=2 texture_updates=0', 'capacity=16', 'resource-live live=0 leaked=0') | Out-Null
    Invoke-SmokeText 'lightmap-gpu-atlas-grow-vulkan' 'vulkan' @('--width=320', '--height=180', '--frames=2', '--lightmap-atlas-grow-test', '--lightmap-atlas') @('lightmap_atlas enabled=1 sets=4 atlases=1 layers=8 updates=0 updated_layers=0 skipped_layers=0 creates=2 texture_updates=0', 'capacity=16', 'resource-live live=0 leaked=0') | Out-Null
    Invoke-SmokeText 'lightmap-gpu-atlas-reserve-d3d11' 'd3d11' @('--width=320', '--height=180', '--frames=3', '--lightmap-atlas-reserve-test', '--lightmap-atlas') @('lightmap_atlas enabled=1 sets=5 atlases=1 layers=12 updates=1 updated_layers=4 skipped_layers=8 creates=2 texture_updates=1', 'capacity=16', 'resource-live live=0 leaked=0') | Out-Null
    Invoke-SmokeText 'lightmap-gpu-atlas-reserve-vulkan' 'vulkan' @('--width=320', '--height=180', '--frames=3', '--lightmap-atlas-reserve-test', '--lightmap-atlas') @('lightmap_atlas enabled=1 sets=5 atlases=1 layers=12 updates=1 updated_layers=4 skipped_layers=8 creates=2 texture_updates=1', 'capacity=16', 'resource-live live=0 leaked=0') | Out-Null
    Invoke-SmokeText 'lightmap-gpu-atlas-default-d3d11' 'd3d11' @('--width=320', '--height=180', '--frames=4', '--lightmap-atlas-test') @('lightmap_atlas enabled=1 sets=3 atlases=1', 'resource-live live=0 leaked=0') | Out-Null
    Invoke-SmokeText 'lightmap-gpu-atlas-default-vulkan' 'vulkan' @('--width=320', '--height=180', '--frames=4', '--lightmap-atlas-test') @('lightmap_atlas enabled=1 sets=3 atlases=1', 'resource-live live=0 leaked=0') | Out-Null
    Invoke-SmokeText 'lightmap-gpu-atlas-off-d3d11' 'd3d11' @('--width=320', '--height=180', '--frames=4', '--lightmap-atlas-test', '--no-lightmap-atlas') @('lightmap_atlas enabled=0 sets=3 atlases=0', 'resource-live live=0 leaked=0') | Out-Null
    Invoke-SmokeText 'lightmap-gpu-atlas-off-vulkan' 'vulkan' @('--width=320', '--height=180', '--frames=4', '--lightmap-atlas-test', '--no-lightmap-atlas') @('lightmap_atlas enabled=0 sets=3 atlases=0', 'resource-live live=0 leaked=0') | Out-Null
    Invoke-SmokeText 'lightmap-gpu-atlas-cache-d3d11' 'd3d11' @('--width=320', '--height=180', '--frames=4', '--lightmap-atlas-cache-test') @('cache_hits=1', 'creates=1', 'resource-live live=0 leaked=0') | Out-Null
    Invoke-SmokeText 'lightmap-gpu-atlas-cache-vulkan' 'vulkan' @('--width=320', '--height=180', '--frames=4', '--lightmap-atlas-cache-test') @('cache_hits=1', 'creates=1', 'resource-live live=0 leaked=0') | Out-Null
    Invoke-SmokeText 'lightmap-gpu-atlas-cache-evict-d3d11' 'd3d11' @('--width=320', '--height=180', '--frames=4', '--lightmap-atlas-cache-evict-test') @('cache_sets=1', 'cache_evictions=1', 'creates=3', 'releases=1', 'resource-live live=0 leaked=0') | Out-Null
    Invoke-SmokeText 'lightmap-gpu-atlas-cache-evict-vulkan' 'vulkan' @('--width=320', '--height=180', '--frames=4', '--lightmap-atlas-cache-evict-test') @('cache_sets=1', 'cache_evictions=1', 'creates=3', 'releases=1', 'resource-live live=0 leaked=0') | Out-Null
    Invoke-SmokeText 'lightmap-gpu-atlas-async-pending-d3d11' 'd3d11' @('--width=320', '--height=180', '--frames=2', '--lightmap-atlas-test', '--lightmap-atlas', '--lightmap-atlas-async') @('lightmap_atlas enabled=1 sets=3 atlases=1 layers=5 updates=1 updated_layers=3', 'pending_uploads=3 deferred_uploads=3', 'resource-live live=0 leaked=0') | Out-Null
    Invoke-SmokeText 'lightmap-gpu-atlas-async-pending-vulkan' 'vulkan' @('--width=320', '--height=180', '--frames=2', '--lightmap-atlas-test', '--lightmap-atlas', '--lightmap-atlas-async') @('lightmap_atlas enabled=1 sets=3 atlases=1 layers=5 updates=1 updated_layers=3', 'pending_uploads=3 deferred_uploads=3', 'resource-live live=0 leaked=0') | Out-Null
    Invoke-SmokeText 'lightmap-gpu-atlas-async-d3d11' 'd3d11' @('--width=320', '--height=180', '--frames=4', '--lightmap-atlas-test', '--lightmap-atlas', '--lightmap-atlas-async') @('lightmap_atlas enabled=1 sets=3 atlases=1 layers=5 updates=1 updated_layers=3', 'pending_uploads=0 deferred_uploads=3', 'resource-live live=0 leaked=0') | Out-Null
    Invoke-SmokeText 'lightmap-gpu-atlas-async-vulkan' 'vulkan' @('--width=320', '--height=180', '--frames=4', '--lightmap-atlas-test', '--lightmap-atlas', '--lightmap-atlas-async') @('lightmap_atlas enabled=1 sets=3 atlases=1 layers=5 updates=1 updated_layers=3', 'pending_uploads=0 deferred_uploads=3', 'resource-live live=0 leaked=0') | Out-Null
    Invoke-Smoke 'deferred-lightmap-multi-d3d11' 'd3d11' @('--width=320', '--height=180', '--frames=3', '--deferred', '--lightmap-multi', '--shadows') @('GBuffer Static Lighting Clear') '8D8BCE03F3F7CFB76C67669BA24D2F088FEF6578EB48E260F76A162DB60F709F' | Out-Null
    Invoke-Smoke 'deferred-lightmap-multi-vulkan' 'vulkan' @('--width=320', '--height=180', '--frames=3', '--deferred', '--lightmap-multi', '--shadows') @('GBuffer Static Lighting Clear') 'D23F1775FBDFB3E21B2C07BC0FA31B58CF03334E7795C69CDD16233841973A27' | Out-Null
    Invoke-SmokeText 'lightmap-sets-9-d3d11' 'd3d11' @('--width=320', '--height=180', '--frames=4', '--lightmap-sets=9', '--shadows') @('lightmap_sets=9 lightmap_groups=2') | Out-Null
    Invoke-SmokeText 'lightmap-sets-9-vulkan' 'vulkan' @('--width=320', '--height=180', '--frames=4', '--lightmap-sets=9', '--shadows') @('lightmap_sets=9 lightmap_groups=2') | Out-Null
    Invoke-SmokeText 'deferred-lightmap-sets-9-d3d11' 'd3d11' @('--width=320', '--height=180', '--frames=4', '--deferred', '--lightmap-sets=9', '--shadows') @('lightmap_sets=9 lightmap_groups=2') | Out-Null
    Invoke-SmokeText 'deferred-lightmap-sets-9-vulkan' 'vulkan' @('--width=320', '--height=180', '--frames=4', '--deferred', '--lightmap-sets=9', '--shadows') @('lightmap_sets=9 lightmap_groups=2') | Out-Null
    Invoke-SmokeText 'deferred-lightmap-sparse-groups-d3d11' 'd3d11' @('--width=320', '--height=180', '--frames=4', '--deferred', '--lightmap-sets=9', '--lightmap-sparse') @('lightmap_sets=9 lightmap_groups=2 lightmap_active_groups=1') | Out-Null
    Invoke-SmokeText 'deferred-lightmap-sparse-groups-vulkan' 'vulkan' @('--width=320', '--height=180', '--frames=4', '--deferred', '--lightmap-sets=9', '--lightmap-sparse') @('lightmap_sets=9 lightmap_groups=2 lightmap_active_groups=1') | Out-Null
    Invoke-SmokeText 'lightmap-gpu-cache-d3d11' 'd3d11' @('--width=320', '--height=180', '--frames=4', '--lightmap-cache-test') @('lightmap_gpu_cache sets=3 creates=4 reuses=6 releases=1', 'lightmap_hash computes=0 reuses=10', 'lightmap_pack computes=0 reuses=4') | Out-Null
    Invoke-SmokeText 'lightmap-gpu-cache-vulkan' 'vulkan' @('--width=320', '--height=180', '--frames=4', '--lightmap-cache-test') @('lightmap_gpu_cache sets=3 creates=4 reuses=6 releases=1', 'lightmap_hash computes=0 reuses=10', 'lightmap_pack computes=0 reuses=4') | Out-Null
    Invoke-SmokeText 'lightmap-gpu-update-d3d11' 'd3d11' @('--width=320', '--height=180', '--frames=4', '--lightmap-update-test') @('lightmap_gpu_update sets=3 creates=3 updates=1 reuses=2 releases=0', 'lightmap_pack computes=0 reuses=4', 'lightmap_upload zero_copy=4 copies=0 layers=6 skipped=2') | Out-Null
    Invoke-SmokeText 'lightmap-gpu-update-vulkan' 'vulkan' @('--width=320', '--height=180', '--frames=4', '--lightmap-update-test') @('lightmap_gpu_update sets=3 creates=3 updates=1 reuses=2 releases=0', 'lightmap_pack computes=0 reuses=4', 'lightmap_upload zero_copy=4 copies=0 layers=6 skipped=2') | Out-Null
    Invoke-SmokeText 'lightmap-gpu-pack-fallback-d3d11' 'd3d11' @('--width=320', '--height=180', '--frames=4', '--lightmap-pack-fallback-test') @('lightmap_gpu_fallback sets=3 creates=3 updates=1 reuses=2 releases=0', 'lightmap_pack computes=1 reuses=3', 'lightmap_upload zero_copy=4 copies=0 layers=4 skipped=0', 'resource-live live=0 leaked=0') | Out-Null
    Invoke-SmokeText 'lightmap-gpu-pack-fallback-vulkan' 'vulkan' @('--width=320', '--height=180', '--frames=4', '--lightmap-pack-fallback-test') @('lightmap_gpu_fallback sets=3 creates=3 updates=1 reuses=2 releases=0', 'lightmap_pack computes=1 reuses=3', 'lightmap_upload zero_copy=4 copies=0 layers=4 skipped=0', 'resource-live live=0 leaked=0') | Out-Null
    Invoke-SmokeText 'lightmap-gpu-alias-d3d11' 'd3d11' @('--width=320', '--height=180', '--frames=2', '--lightmap-alias-test') @('lightmap_gpu_alias sets=1 creates=2 aliases=1 releases=1', 'resource-live live=0 leaked=0') | Out-Null
    Invoke-SmokeText 'lightmap-gpu-alias-vulkan' 'vulkan' @('--width=320', '--height=180', '--frames=2', '--lightmap-alias-test') @('lightmap_gpu_alias sets=1 creates=2 aliases=1 releases=1', 'resource-live live=0 leaked=0') | Out-Null
    Invoke-SmokeText 'lightmap-gpu-alias-budget-d3d11' 'd3d11' @('--width=320', '--height=180', '--frames=2', '--lightmap-alias-budget-test') @('lightmap_gpu_alias_budget sets=3 resident=3 resident_bytes=2624 creates=2 aliases=1 pending_bytes=0', 'resource-live live=0 leaked=0') | Out-Null
    Invoke-SmokeText 'lightmap-gpu-alias-budget-vulkan' 'vulkan' @('--width=320', '--height=180', '--frames=2', '--lightmap-alias-budget-test') @('lightmap_gpu_alias_budget sets=3 resident=3 resident_bytes=2624 creates=2 aliases=1 pending_bytes=0', 'resource-live live=0 leaked=0') | Out-Null
    Invoke-SmokeText 'lightmap-gpu-alias-update-d3d11' 'd3d11' @('--width=320', '--height=180', '--frames=2', '--lightmap-alias-update-test') @('lightmap_gpu_alias_update sets=3 creates=3 updates=0 reuses=2 aliases=1 releases=0', 'resource-live live=0 leaked=0') | Out-Null
    Invoke-SmokeText 'lightmap-gpu-alias-update-vulkan' 'vulkan' @('--width=320', '--height=180', '--frames=2', '--lightmap-alias-update-test') @('lightmap_gpu_alias_update sets=3 creates=3 updates=0 reuses=2 aliases=1 releases=0', 'resource-live live=0 leaked=0') | Out-Null
    Invoke-SmokeText 'lightmap-gpu-alias-update-all-d3d11' 'd3d11' @('--width=320', '--height=180', '--frames=2', '--lightmap-alias-update-all-test') @('lightmap_gpu_alias_update sets=3 creates=3 updates=1 reuses=1 aliases=1 releases=0', 'resource-live live=0 leaked=0') | Out-Null
    Invoke-SmokeText 'lightmap-gpu-alias-update-all-vulkan' 'vulkan' @('--width=320', '--height=180', '--frames=2', '--lightmap-alias-update-all-test') @('lightmap_gpu_alias_update sets=3 creates=3 updates=1 reuses=1 aliases=1 releases=0', 'resource-live live=0 leaked=0') | Out-Null
    Invoke-SmokeText 'lightmap-gpu-texture-cache-d3d11' 'd3d11' @('--width=320', '--height=180', '--frames=3', '--lightmap-texture-cache-test') @('lightmap_gpu_texture_cache sets=3 creates=2 hits=1 evictions=0 releases=0 cached=1 cached_bytes=4096', 'resource-live live=0 leaked=0') | Out-Null
    Invoke-SmokeText 'lightmap-gpu-texture-cache-vulkan' 'vulkan' @('--width=320', '--height=180', '--frames=3', '--lightmap-texture-cache-test') @('lightmap_gpu_texture_cache sets=3 creates=2 hits=1 evictions=0 releases=0 cached=1 cached_bytes=4096', 'resource-live live=0 leaked=0') | Out-Null
    Invoke-SmokeText 'lightmap-gpu-texture-cache-eviction-d3d11' 'd3d11' @('--width=320', '--height=180', '--frames=4', '--lightmap-texture-cache-eviction-test') @('lightmap_gpu_texture_cache_eviction sets=4 creates=3 hits=1 evictions=1 releases=1 cached=1 cached_bytes=1024', 'resource-live live=0 leaked=0') | Out-Null
    Invoke-SmokeText 'lightmap-gpu-texture-cache-eviction-vulkan' 'vulkan' @('--width=320', '--height=180', '--frames=4', '--lightmap-texture-cache-eviction-test') @('lightmap_gpu_texture_cache_eviction sets=4 creates=3 hits=1 evictions=1 releases=1 cached=1 cached_bytes=1024', 'resource-live live=0 leaked=0') | Out-Null
    Invoke-SmokeText 'lightmap-gpu-texture-cache-shrink-d3d11' 'd3d11' @('--width=320', '--height=180', '--frames=5', '--lightmap-texture-cache-shrink-test') @('lightmap_gpu_texture_cache_shrink sets=4 creates=3 hits=1 evictions=1 releases=1 cached=1 cached_bytes=1024', 'resource-live live=0 leaked=0') | Out-Null
    Invoke-SmokeText 'lightmap-gpu-texture-cache-shrink-vulkan' 'vulkan' @('--width=320', '--height=180', '--frames=5', '--lightmap-texture-cache-shrink-test') @('lightmap_gpu_texture_cache_shrink sets=4 creates=3 hits=1 evictions=1 releases=1 cached=1 cached_bytes=1024', 'resource-live live=0 leaked=0') | Out-Null
    Invoke-SmokeText 'lightmap-residency-d3d11' 'd3d11' @('--width=320', '--height=180', '--frames=4', '--lightmap-residency-test') @('lightmap_resident sets=9 resident=1 budget=1', 'lightmap_resident_uploads creates=1 releases=0', 'lightmap_resident_pending pending=0', 'resource-live live=0 leaked=0') | Out-Null
    Invoke-SmokeText 'lightmap-residency-vulkan' 'vulkan' @('--width=320', '--height=180', '--frames=4', '--lightmap-residency-test') @('lightmap_resident sets=9 resident=1 budget=1', 'lightmap_resident_uploads creates=1 releases=0', 'lightmap_resident_pending pending=0', 'resource-live live=0 leaked=0') | Out-Null
    Invoke-SmokeText 'lightmap-residency-lru-d3d11' 'd3d11' @('--width=320', '--height=180', '--frames=4', '--lightmap-residency-lru-test') @('lightmap_resident sets=9 resident=3 budget=3', 'lightmap_resident_uploads creates=3 releases=0', 'lightmap_resident_pending pending=0', 'resource-live live=0 leaked=0') | Out-Null
    Invoke-SmokeText 'lightmap-residency-lru-vulkan' 'vulkan' @('--width=320', '--height=180', '--frames=4', '--lightmap-residency-lru-test') @('lightmap_resident sets=9 resident=3 budget=3', 'lightmap_resident_uploads creates=3 releases=0', 'lightmap_resident_pending pending=0', 'resource-live live=0 leaked=0') | Out-Null
    Invoke-SmokeText 'lightmap-residency-restore-d3d11' 'd3d11' @('--width=320', '--height=180', '--frames=1', '--lightmap-residency-restore-test') @('lightmap_resident sets=9 resident=3 budget=4', 'lightmap_resident_uploads creates=3 releases=0', 'lightmap_resident_pending pending=1 restore_budget=2', 'resource-live live=0 leaked=0') | Out-Null
    Invoke-SmokeText 'lightmap-residency-restore-vulkan' 'vulkan' @('--width=320', '--height=180', '--frames=1', '--lightmap-residency-restore-test') @('lightmap_resident sets=9 resident=3 budget=4', 'lightmap_resident_uploads creates=3 releases=0', 'lightmap_resident_pending pending=1 restore_budget=2', 'resource-live live=0 leaked=0') | Out-Null
    Invoke-SmokeText 'lightmap-residency-restore-budget1-d3d11' 'd3d11' @('--width=320', '--height=180', '--frames=1', '--lightmap-residency-restore-test', '--lightmap-restore-budget=1') @('lightmap_resident sets=9 resident=2 budget=4', 'lightmap_resident_uploads creates=2 releases=0', 'lightmap_resident_pending pending=2 restore_budget=1', 'resource-live live=0 leaked=0') | Out-Null
    Invoke-SmokeText 'lightmap-residency-restore-budget1-vulkan' 'vulkan' @('--width=320', '--height=180', '--frames=1', '--lightmap-residency-restore-test', '--lightmap-restore-budget=1') @('lightmap_resident sets=9 resident=2 budget=4', 'lightmap_resident_uploads creates=2 releases=0', 'lightmap_resident_pending pending=2 restore_budget=1', 'resource-live live=0 leaked=0') | Out-Null
    Invoke-SmokeText 'lightmap-residency-restore-bytes1-d3d11' 'd3d11' @('--width=320', '--height=180', '--frames=1', '--lightmap-residency-restore-test', '--lightmap-restore-budget=0', '--lightmap-restore-bytes=1') @('lightmap_resident sets=9 resident=1 budget=4', 'lightmap_resident_uploads creates=1 releases=0', 'lightmap_resident_bytes resident=1024 pending=7632', 'lightmap_resident_pending pending=3 restore_budget=0 restore_bytes_budget=1', 'resource-live live=0 leaked=0') | Out-Null
    Invoke-SmokeText 'lightmap-residency-restore-bytes1-vulkan' 'vulkan' @('--width=320', '--height=180', '--frames=1', '--lightmap-residency-restore-test', '--lightmap-restore-budget=0', '--lightmap-restore-bytes=1') @('lightmap_resident sets=9 resident=1 budget=4', 'lightmap_resident_uploads creates=1 releases=0', 'lightmap_resident_bytes resident=1024 pending=7632', 'lightmap_resident_pending pending=3 restore_budget=0 restore_bytes_budget=1', 'resource-live live=0 leaked=0') | Out-Null
    Invoke-SmokeText 'lightmap-residency-restore-fit-d3d11' 'd3d11' @('--width=320', '--height=180', '--frames=1', '--lightmap-residency-restore-fit-test') @('lightmap_resident sets=4 resident=3 budget=4', 'lightmap_resident_uploads creates=3 releases=0', 'lightmap_resident_bytes resident=6720 pending=1936', 'lightmap_resident_pending pending=1 restore_budget=2', 'resource-live live=0 leaked=0') | Out-Null
    Invoke-SmokeText 'lightmap-residency-restore-fit-vulkan' 'vulkan' @('--width=320', '--height=180', '--frames=1', '--lightmap-residency-restore-fit-test') @('lightmap_resident sets=4 resident=3 budget=4', 'lightmap_resident_uploads creates=3 releases=0', 'lightmap_resident_bytes resident=6720 pending=1936', 'lightmap_resident_pending pending=1 restore_budget=2', 'resource-live live=0 leaked=0') | Out-Null
    Invoke-SmokeText 'lightmap-residency-restore-fit-complete-d3d11' 'd3d11' @('--width=320', '--height=180', '--frames=4', '--lightmap-residency-restore-fit-test') @('lightmap_resident sets=4 resident=4 budget=4', 'lightmap_resident_uploads creates=4 releases=0', 'lightmap_resident_incremental uploads=1', 'lightmap_resident_bytes resident=8656 pending=0', 'lightmap_resident_pending pending=0', 'resource-live live=0 leaked=0') | Out-Null
    Invoke-SmokeText 'lightmap-residency-restore-fit-complete-vulkan' 'vulkan' @('--width=320', '--height=180', '--frames=4', '--lightmap-residency-restore-fit-test') @('lightmap_resident sets=4 resident=4 budget=4', 'lightmap_resident_uploads creates=4 releases=0', 'lightmap_resident_incremental uploads=1', 'lightmap_resident_bytes resident=8656 pending=0', 'lightmap_resident_pending pending=0', 'resource-live live=0 leaked=0') | Out-Null
    Invoke-SmokeText 'lightmap-residency-restore-stalled-d3d11' 'd3d11' @('--width=320', '--height=180', '--frames=4', '--lightmap-residency-restore-test', '--lightmap-restore-budget=0', '--lightmap-restore-bytes=1') @('lightmap_resident sets=9 resident=1 budget=4', 'lightmap_resident_uploads creates=1 releases=0', 'lightmap_resident_incremental uploads=0', 'lightmap_resident_bytes resident=1024 pending=7632', 'lightmap_resident_pending pending=3 restore_budget=0 restore_bytes_budget=1 restore_stalled=1', 'resource-live live=0 leaked=0') | Out-Null
    Invoke-SmokeText 'lightmap-residency-restore-stalled-vulkan' 'vulkan' @('--width=320', '--height=180', '--frames=4', '--lightmap-residency-restore-test', '--lightmap-restore-budget=0', '--lightmap-restore-bytes=1') @('lightmap_resident sets=9 resident=1 budget=4', 'lightmap_resident_uploads creates=1 releases=0', 'lightmap_resident_incremental uploads=0', 'lightmap_resident_bytes resident=1024 pending=7632', 'lightmap_resident_pending pending=3 restore_budget=0 restore_bytes_budget=1 restore_stalled=1', 'resource-live live=0 leaked=0') | Out-Null
    Invoke-SmokeText 'lightmap-residency-resident-bytes-d3d11' 'd3d11' @('--width=320', '--height=180', '--frames=1', '--lightmap-residency-restore-test', '--lightmap-resident-bytes=3000') @('lightmap_resident sets=9 resident=2 budget=4 resident_bytes_budget=3000', 'lightmap_resident_uploads creates=2 releases=0', 'lightmap_resident_bytes resident=2624 pending=0', 'lightmap_resident_pending pending=0', 'resource-live live=0 leaked=0') | Out-Null
    Invoke-SmokeText 'lightmap-residency-resident-bytes-vulkan' 'vulkan' @('--width=320', '--height=180', '--frames=1', '--lightmap-residency-restore-test', '--lightmap-resident-bytes=3000') @('lightmap_resident sets=9 resident=2 budget=4 resident_bytes_budget=3000', 'lightmap_resident_uploads creates=2 releases=0', 'lightmap_resident_bytes resident=2624 pending=0', 'lightmap_resident_pending pending=0', 'resource-live live=0 leaked=0') | Out-Null
    Invoke-SmokeText 'lightmap-residency-switch-retention-d3d11' 'd3d11' @('--width=320', '--height=180', '--frames=6', '--lightmap-residency-switch-test') @('lightmap_resident sets=9 resident=2 budget=1 resident_bytes_budget=0 retention=2', 'lightmap_resident_uploads creates=2 releases=0', 'lightmap_resident_pending pending=0 restore_stalled=0', 'resource-live live=0 leaked=0') | Out-Null
    Invoke-SmokeText 'lightmap-residency-switch-retention-vulkan' 'vulkan' @('--width=320', '--height=180', '--frames=6', '--lightmap-residency-switch-test') @('lightmap_resident sets=9 resident=2 budget=1 resident_bytes_budget=0 retention=2', 'lightmap_resident_uploads creates=2 releases=0', 'lightmap_resident_pending pending=0 restore_stalled=0', 'resource-live live=0 leaked=0') | Out-Null
    Invoke-SmokeText 'lightmap-residency-switch-no-retention-d3d11' 'd3d11' @('--width=320', '--height=180', '--frames=6', '--lightmap-residency-switch-test', '--lightmap-resident-retention=0') @('lightmap_resident sets=9 resident=1 budget=1 resident_bytes_budget=0 retention=0', 'lightmap_resident_uploads creates=6 releases=5', 'lightmap_resident_pending pending=0 restore_stalled=0', 'resource-live live=0 leaked=0') | Out-Null
    Invoke-SmokeText 'lightmap-residency-switch-no-retention-vulkan' 'vulkan' @('--width=320', '--height=180', '--frames=6', '--lightmap-residency-switch-test', '--lightmap-resident-retention=0') @('lightmap_resident sets=9 resident=1 budget=1 resident_bytes_budget=0 retention=0', 'lightmap_resident_uploads creates=6 releases=5', 'lightmap_resident_pending pending=0 restore_stalled=0', 'resource-live live=0 leaked=0') | Out-Null
    Invoke-SmokeText 'lightmap-residency-retention-expiry-d3d11' 'd3d11' @('--width=320', '--height=180', '--frames=6', '--lightmap-residency-retention-expiry-test') @('lightmap_resident sets=9 resident=1 budget=1 resident_bytes_budget=0 retention=2', 'lightmap_resident_uploads creates=2 releases=1', 'lightmap_resident_pending pending=0 restore_stalled=0', 'resource-live live=0 leaked=0') | Out-Null
    Invoke-SmokeText 'lightmap-residency-retention-expiry-vulkan' 'vulkan' @('--width=320', '--height=180', '--frames=6', '--lightmap-residency-retention-expiry-test') @('lightmap_resident sets=9 resident=1 budget=1 resident_bytes_budget=0 retention=2', 'lightmap_resident_uploads creates=2 releases=1', 'lightmap_resident_pending pending=0 restore_stalled=0', 'resource-live live=0 leaked=0') | Out-Null
    Invoke-SmokeText 'lightmap-residency-reorder-d3d11' 'd3d11' @('--width=320', '--height=180', '--frames=3', '--lightmap-residency-reorder-test') @('lightmap_resident sets=4 resident=2 budget=1 resident_bytes_budget=0 retention=2', 'lightmap_resident_uploads creates=2 releases=0', 'lightmap_resident_pending pending=0 restore_stalled=0', 'resource-live live=0 leaked=0') | Out-Null
    Invoke-SmokeText 'lightmap-residency-reorder-vulkan' 'vulkan' @('--width=320', '--height=180', '--frames=3', '--lightmap-residency-reorder-test') @('lightmap_resident sets=4 resident=2 budget=1 resident_bytes_budget=0 retention=2', 'lightmap_resident_uploads creates=2 releases=0', 'lightmap_resident_pending pending=0 restore_stalled=0', 'resource-live live=0 leaked=0') | Out-Null

    Invoke-Smoke 'deferred-lightmap-shadow-mask-d3d11' 'd3d11' @('--width=320', '--height=180', '--frames=3', '--deferred', '--lightmap-shadow-mask') @('GBuffer Static Lighting Clear') '39554F1D0432260102FC601DF167BD7D86BF49F714AAEC5861185E46842F16A7' | Out-Null
    Invoke-Smoke 'deferred-lightmap-shadow-mask-vulkan' 'vulkan' @('--width=320', '--height=180', '--frames=3', '--deferred', '--lightmap-shadow-mask') @('GBuffer Static Lighting Clear') '677204EFA09D2B235D7922840EC6CDC6750F46CB289C3C14D63CB6CF3748F2FD' | Out-Null
    Invoke-Smoke 'deferred-lightmap-shadow-mask-shadows-d3d11' 'd3d11' @('--width=320', '--height=180', '--frames=3', '--deferred', '--lightmap-shadow-mask', '--shadows') @('GBuffer Static Lighting Clear') '3F9F814A23AA259B03856B9677EE48DF7E4DE264C8CE0A3B1F0AA7AD3A43E06A' | Out-Null
    Invoke-Smoke 'deferred-lightmap-shadow-mask-shadows-vulkan' 'vulkan' @('--width=320', '--height=180', '--frames=3', '--deferred', '--lightmap-shadow-mask', '--shadows') @('GBuffer Static Lighting Clear') '0C51B2C6D9C5D28636970680A47AC74F55226CC12E8DF3B0D27A44C257AA5B5E' | Out-Null
    Invoke-Smoke 'deferred-distance-shadow-mask-d3d11' 'd3d11' @('--width=320', '--height=180', '--frames=3', '--deferred', '--distance-shadow-mask', '--shadows') @('GBuffer Static Lighting Clear') 'CCB707812D11458E0354FCBEE47AAA670A077F6BABA91E5BF1CEC2DE95EF423A' | Out-Null
    Invoke-Smoke 'deferred-distance-shadow-mask-vulkan' 'vulkan' @('--width=320', '--height=180', '--frames=3', '--deferred', '--distance-shadow-mask', '--shadows') @('GBuffer Static Lighting Clear') '9C125F56D4325351620DA715289ADCD4B2119B9F499C652DB6E3D3E09E56720F' | Out-Null
    Invoke-Smoke 'deferred-probe-custom-d3d11' 'd3d11' @('--width=320', '--height=180', '--frames=3', '--deferred', '--probe=custom') @('deferred_active=1', 'GBuffer Static Lighting Clear') '304493B66500F489315EA5E60212C161F426671660F36CBB9E89B0B09E962781' | Out-Null
    Invoke-Smoke 'deferred-probe-custom-vulkan' 'vulkan' @('--width=320', '--height=180', '--frames=3', '--deferred', '--probe=custom') @('deferred_active=1', 'GBuffer Static Lighting Clear') '304493B66500F489315EA5E60212C161F426671660F36CBB9E89B0B09E962781' | Out-Null
    Invoke-Smoke 'deferred-probe-custom-shadows-d3d11' 'd3d11' @('--width=320', '--height=180', '--frames=3', '--deferred', '--probe=custom', '--shadows') @('deferred_active=1', 'GBuffer Static Lighting Clear') '63B732CD2E7E6D53048CE94FF077D0A983CE6434C42CF1A66864890572A7CC67' | Out-Null
    Invoke-Smoke 'deferred-probe-custom-shadows-vulkan' 'vulkan' @('--width=320', '--height=180', '--frames=3', '--deferred', '--probe=custom', '--shadows') @('deferred_active=1', 'GBuffer Static Lighting Clear') '63B732CD2E7E6D53048CE94FF077D0A983CE6434C42CF1A66864890572A7CC67' | Out-Null
    Invoke-Smoke 'deferred-probe-volume-d3d11' 'd3d11' @('--width=320', '--height=180', '--frames=3', '--deferred', '--probe=volume') @('deferred_active=1', 'GBuffer Static Lighting Clear', 'probe_volume volumes=1 probes=8') '6D08455353D9541FDE0384BA525DEE6076DB10E45C62B1414A9EF98AF9B87DC1' | Out-Null
    Invoke-Smoke 'deferred-probe-volume-vulkan' 'vulkan' @('--width=320', '--height=180', '--frames=3', '--deferred', '--probe=volume') @('deferred_active=1', 'GBuffer Static Lighting Clear', 'probe_volume volumes=1 probes=8') '6D08455353D9541FDE0384BA525DEE6076DB10E45C62B1414A9EF98AF9B87DC1' | Out-Null
    Invoke-Smoke 'deferred-probe-occlusion-d3d11' 'd3d11' @('--width=320', '--height=180', '--frames=3', '--deferred', '--probe=custom', '--probe-occlusion') @('deferred_active=1', 'GBuffer Static Lighting Clear') '6892B0806787EC0DC13823C5AE0CEA0D111898E550F379F35B73AF9446A157D4' | Out-Null
    Invoke-Smoke 'deferred-probe-occlusion-vulkan' 'vulkan' @('--width=320', '--height=180', '--frames=3', '--deferred', '--probe=custom', '--probe-occlusion') @('deferred_active=1', 'GBuffer Static Lighting Clear') '6892B0806787EC0DC13823C5AE0CEA0D111898E550F379F35B73AF9446A157D4' | Out-Null
    Invoke-Smoke 'skin-cpu-d3d11' 'd3d11' @('--width=320', '--height=180', '--frames=3', '--skin', '--skin-cpu') @('skin_compute=1', 'skin_dispatches=0') '8B0C3173D1AB44BA57FBC1A0463671BD8CC0197BC9DA88463981838D063F45F6' | Out-Null
    Invoke-Smoke 'skin-morph-cpu-d3d11' 'd3d11' @('--width=320', '--height=180', '--frames=3', '--skin-morph', '--skin-cpu') @('skin_compute=1', 'skin_dispatches=0') '8BF8F9F76E4DEFD8223FA28EE6C0C67D831107ADD6174243B831F45E005E23C3' | Out-Null
    Invoke-Smoke 'skin-cpu-vulkan' 'vulkan' @('--width=320', '--height=180', '--frames=3', '--skin', '--skin-cpu') @('skin_compute=1', 'skin_dispatches=0') '8B0C3173D1AB44BA57FBC1A0463671BD8CC0197BC9DA88463981838D063F45F6' | Out-Null
    Invoke-Smoke 'skin-morph-cpu-vulkan' 'vulkan' @('--width=320', '--height=180', '--frames=3', '--skin-morph', '--skin-cpu') @('skin_compute=1', 'skin_dispatches=0') '8BF8F9F76E4DEFD8223FA28EE6C0C67D831107ADD6174243B831F45E005E23C3' | Out-Null
    Invoke-Smoke 'morph-targets-9-d3d11' 'd3d11' @('--width=320', '--height=180', '--frames=3', '--skin-morph', '--morph-targets=9') @('skin_compute=1', 'skin_dispatches=1') 'E7A0D97D22C5FF8248026D4DE3B509486F2B28BF93B955B0E21024C7A5A2C024' | Out-Null
    Invoke-Smoke 'morph-targets-9-cpu-d3d11' 'd3d11' @('--width=320', '--height=180', '--frames=3', '--skin-morph', '--morph-targets=9', '--skin-cpu') @('skin_compute=1', 'skin_dispatches=0') 'E7A0D97D22C5FF8248026D4DE3B509486F2B28BF93B955B0E21024C7A5A2C024' | Out-Null
    Invoke-Smoke 'morph-targets-9-vulkan' 'vulkan' @('--width=320', '--height=180', '--frames=3', '--skin-morph', '--morph-targets=9') @('skin_compute=1', 'skin_dispatches=1') 'E7A0D97D22C5FF8248026D4DE3B509486F2B28BF93B955B0E21024C7A5A2C024' | Out-Null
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
    Invoke-Smoke 'skin-sparse-auto-d3d11' 'd3d11' @('--width=320', '--height=180', '--frames=3', '--skin-sparse', '--skin-vertex') @('skin_compute=1', 'skin_dispatches=1') '628C0DBA5FE4CAA475AAD3FA4F53386F9074164848516DA01343DD6E48036FC2' | Out-Null
    Invoke-Smoke 'skin-sparse-12-auto-d3d11' 'd3d11' @('--width=320', '--height=180', '--frames=3', '--skin-sparse-12', '--skin-vertex') @('skin_compute=1', 'skin_dispatches=1') '681119D6EABBE277101FBB34E8EEFC2996B3D1A00EF2E23F0CA13652E80430FA' | Out-Null
    Invoke-Smoke 'skin-sparse-12-auto-vulkan' 'vulkan' @('--width=320', '--height=180', '--frames=3', '--skin-sparse-12', '--skin-vertex') @('skin_compute=1', 'skin_dispatches=1') '681119D6EABBE277101FBB34E8EEFC2996B3D1A00EF2E23F0CA13652E80430FA' | Out-Null
    Invoke-Smoke 'skin-many-bones-auto-d3d11' 'd3d11' @('--width=320', '--height=180', '--frames=3', '--skin-many-bones') @('skin_compute=1', 'skin_dispatches=1') '8B0C3173D1AB44BA57FBC1A0463671BD8CC0197BC9DA88463981838D063F45F6' | Out-Null
    Invoke-Smoke 'skin-many-bones-auto-vulkan' 'vulkan' @('--width=320', '--height=180', '--frames=3', '--skin-many-bones') @('skin_compute=1', 'skin_dispatches=1') '8B0C3173D1AB44BA57FBC1A0463671BD8CC0197BC9DA88463981838D063F45F6' | Out-Null
    Invoke-SmokeText 'skin-bounds-static-cull' 'd3d11' @('--width=320', '--height=180', '--frames=3', '--skin-bounds-test') @('visible_instances=0', 'skin_bounds=0') | Out-Null
    Invoke-Smoke 'skin-bounds-d3d11' 'd3d11' @('--width=320', '--height=180', '--frames=3', '--skin-bounds-test', '--skin-bounds') @('visible_instances=3', 'skin_dispatches=1', 'skin_bounds=3') '9B69A19D8E8E7913C7117C5CADF5970F6EC1948A07815EFF0877B1AE5F01783D' | Out-Null
    Invoke-SmokeText 'skin-gpu-bounds-d3d11' 'd3d11' @('--width=320', '--height=180', '--frames=8', '--skin-bounds-test', '--skin-gpu-bounds') @('visible_instances=3', 'skin_dispatches=1', 'skin_bounds=3', 'gpu_bounds=1', 'gpu_bounds_readbacks=1', 'resource-live live=0 leaked=0') | Out-Null
    Invoke-SmokeText 'skin-gpu-bounds-vulkan' 'vulkan' @('--width=320', '--height=180', '--frames=8', '--skin-bounds-test', '--skin-gpu-bounds') @('visible_instances=3', 'skin_dispatches=1', 'skin_bounds=3', 'gpu_bounds=1', 'gpu_bounds_readbacks=1', 'resource-live live=0 leaked=0') | Out-Null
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
    Invoke-Smoke 'alpha-outline-selected-d3d11' 'd3d11' @('--width=320', '--height=180', '--frames=8', '--alpha-clip', '--select=1') @('selection: slot=1') '4034AF747EAB8A8FB4061C0B90D24AE629682ED31AAB94B5120422BE44CD9B4E' | Out-Null
    Invoke-Smoke 'alpha-outline-transparent-d3d11' 'd3d11' @('--width=320', '--height=180', '--frames=8', '--alpha-clip', '--alpha-clip-transparent-texture', '--select=1') @('selection: slot=1') '6F69283EED6408239CC3B0388386E93AB2E14694DDC574711BFFCEE6AED12F93' | Out-Null
    Invoke-Smoke 'alpha-outline-transparent-vulkan' 'vulkan' @('--width=320', '--height=180', '--frames=8', '--alpha-clip', '--alpha-clip-transparent-texture', '--select=1') @('selection: slot=1') '6F69283EED6408239CC3B0388386E93AB2E14694DDC574711BFFCEE6AED12F93' | Out-Null
    Invoke-SmokeText 'alpha-clip-pick-d3d11' 'd3d11' @('--width=320', '--height=180', '--frames=8', '--alpha-clip', '--pick=0.5,0.5') @('selection: slot=1') | Out-Null
    Invoke-SmokeText 'alpha-clip-pick-cutout-d3d11' 'd3d11' @('--width=320', '--height=180', '--frames=8', '--alpha-clip', '--alpha-clip-alpha=0.25', '--pick=0.5,0.5') @('selection: none') | Out-Null
    Invoke-SmokeText 'alpha-clip-texture-pick-cutout-d3d11' 'd3d11' @('--width=320', '--height=180', '--frames=8', '--alpha-clip', '--alpha-clip-transparent-texture', '--pick=0.5,0.5') @('selection: none') | Out-Null
    Invoke-SmokeText 'alpha-clip-pick-vulkan' 'vulkan' @('--width=320', '--height=180', '--frames=8', '--alpha-clip', '--pick=0.5,0.5') @('selection: slot=1') | Out-Null
    Invoke-SmokeText 'alpha-clip-pick-cutout-vulkan' 'vulkan' @('--width=320', '--height=180', '--frames=8', '--alpha-clip', '--alpha-clip-alpha=0.25', '--pick=0.5,0.5') @('selection: none') | Out-Null
    Invoke-SmokeText 'alpha-remap-pick-cutout-d3d11' 'd3d11' @('--width=320', '--height=180', '--frames=8', '--alpha-clip', '--alpha-remap-max=0.25', '--pick=0.5,0.5') @('selection: none') | Out-Null
    Invoke-SmokeText 'alpha-remap-pick-visible-d3d11' 'd3d11' @('--width=320', '--height=180', '--frames=8', '--alpha-remap-min=0.75', '--pick=0.5,0.5') @('selection: slot=1') | Out-Null
    Invoke-SmokeText 'alpha-remap-texture-visible-vulkan' 'vulkan' @('--width=320', '--height=180', '--frames=8', '--alpha-clip', '--alpha-clip-transparent-texture', '--alpha-remap-min=0.75', '--pick=0.5,0.5') @('selection: slot=1') | Out-Null
    Invoke-SmokeText 'alpha-remap-instanced-cutout-d3d11' 'd3d11' @('--width=320', '--height=180', '--frames=8', '--alpha-clip', '--alpha-remap-max=0.25', '--pick=0.5,0.5', '--pick-instancing') @('pick_draws: instanced=1 instances=3 fallback=0', 'selection: none') | Out-Null
    Invoke-Smoke 'alpha-remap-forward-visible-d3d11' 'd3d11' @('--width=320', '--height=180', '--frames=8', '--alpha-clip', '--alpha-clip-transparent-texture', '--alpha-remap-min=0.75') @() '41CB8C00C5355FD057727645101FD9B05BB8847CB802D3EF5F7671771BBAA215' | Out-Null
    Invoke-Smoke 'alpha-remap-forward-visible-vulkan' 'vulkan' @('--width=320', '--height=180', '--frames=8', '--alpha-clip', '--alpha-clip-transparent-texture', '--alpha-remap-min=0.75') @() '41CB8C00C5355FD057727645101FD9B05BB8847CB802D3EF5F7671771BBAA215' | Out-Null
    Invoke-Smoke 'alpha-remap-forward-cutout-d3d11' 'd3d11' @('--width=320', '--height=180', '--frames=8', '--alpha-clip', '--alpha-clip-transparent-texture', '--alpha-remap-max=0.25') @() '6F69283EED6408239CC3B0388386E93AB2E14694DDC574711BFFCEE6AED12F93' | Out-Null
    Invoke-Smoke 'alpha-remap-lightmap-visible-d3d11' 'd3d11' @('--width=320', '--height=180', '--frames=8', '--lightmap', '--alpha-clip', '--alpha-clip-transparent-texture', '--alpha-remap-min=0.75') @() '83B2DA76954557B70642E52407457D5D5875798F21B784BB43406125F2E25573' | Out-Null
    Invoke-Smoke 'alpha-remap-deferred-visible-d3d11' 'd3d11' @('--width=320', '--height=180', '--frames=8', '--deferred', '--alpha-clip', '--alpha-clip-transparent-texture', '--alpha-remap-min=0.75') @() 'ADDDCAC033497FD74D3BE9F1C791C21A063F55A4F1717823B145BBC840FF7088' | Out-Null
    Invoke-Smoke 'alpha-remap-shadows-visible-d3d11' 'd3d11' @('--width=320', '--height=180', '--frames=8', '--shadows', '--alpha-clip', '--alpha-clip-transparent-texture', '--alpha-remap-min=0.75') @() 'E060F7601E4D2EA8CF2F60D47404216291554E78327A5F88E8F12C6B8E4F5ADA' | Out-Null
    Invoke-Smoke 'alpha-remap-property-cutout-d3d11' 'd3d11' @('--width=320', '--height=180', '--frames=8', '--material-properties', '--alpha-clip', '--alpha-clip-transparent-texture', '--alpha-remap-max=0.25') @() '6F69283EED6408239CC3B0388386E93AB2E14694DDC574711BFFCEE6AED12F93' | Out-Null
    Invoke-Smoke 'alpha-remap-property-cutout-vulkan' 'vulkan' @('--width=320', '--height=180', '--frames=8', '--material-properties', '--alpha-clip', '--alpha-clip-transparent-texture', '--alpha-remap-max=0.25') @() '6F69283EED6408239CC3B0388386E93AB2E14694DDC574711BFFCEE6AED12F93' | Out-Null
    Invoke-Smoke 'alpha-remap-property-visible-d3d11' 'd3d11' @('--width=320', '--height=180', '--frames=8', '--material-properties', '--alpha-clip', '--alpha-clip-transparent-texture', '--alpha-remap-min=0.75') @() '604BC8C387F3C9601E9A1ED512636188FC90EDB301B4B5003B2F6A852D961B1D' | Out-Null
    Invoke-Smoke 'alpha-remap-texture-property-cutout-d3d11' 'd3d11' @('--width=320', '--height=180', '--frames=8', '--texture-properties', '--alpha-clip', '--alpha-clip-transparent-texture', '--alpha-remap-max=0.25') @() '6F69283EED6408239CC3B0388386E93AB2E14694DDC574711BFFCEE6AED12F93' | Out-Null
    Invoke-Smoke 'alpha-remap-property-shadow-d3d11' 'd3d11' @('--width=320', '--height=180', '--frames=8', '--shadows', '--material-properties', '--alpha-clip', '--alpha-clip-transparent-texture', '--alpha-remap-max=0.25') @() '6F69283EED6408239CC3B0388386E93AB2E14694DDC574711BFFCEE6AED12F93' | Out-Null
    Invoke-Smoke 'alpha-remap-property-deferred-d3d11' 'd3d11' @('--width=320', '--height=180', '--frames=8', '--deferred', '--material-properties', '--alpha-clip', '--alpha-clip-transparent-texture', '--alpha-remap-max=0.25') @() '6F69283EED6408239CC3B0388386E93AB2E14694DDC574711BFFCEE6AED12F93' | Out-Null
    Invoke-SmokeText 'cull-front-plane-pick-d3d11' 'd3d11' @('--width=320', '--height=180', '--frames=8', '--plane', '--cull-mode=front', '--pick=0.5,0.5') @('selection: none') | Out-Null
    Invoke-SmokeText 'cull-off-plane-pick-vulkan' 'vulkan' @('--width=320', '--height=180', '--frames=8', '--plane', '--cull-mode=off', '--pick=0.5,0.5') @('selection: slot=1') | Out-Null
    Invoke-SmokeText 'cull-negative-scale-winding-d3d11' 'd3d11' @('--width=320', '--height=180', '--frames=8', '--plane', '--negative-scale', '--pick=0.5,0.5') @('selection: slot=1') | Out-Null
    Invoke-SmokeText 'cull-negative-scale-instanced-d3d11' 'd3d11' @('--width=320', '--height=180', '--frames=8', '--plane', '--negative-scale', '--pick=0.5,0.5', '--pick-instancing') @('pick_draws: instanced=1 instances=3 fallback=0', 'selection: slot=1') | Out-Null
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
    Invoke-Smoke 'probe-apv-d3d11' 'd3d11' @('--width=320', '--height=180', '--frames=5', '--probe=apv') @('apv volumes=1 cells=1 bricks=1 probes=64') '304493B66500F489315EA5E60212C161F426671660F36CBB9E89B0B09E962781' | Out-Null
    Invoke-Smoke 'probe-apv-vulkan' 'vulkan' @('--width=320', '--height=180', '--frames=5', '--probe=apv') @('apv volumes=1 cells=1 bricks=1 probes=64') '304493B66500F489315EA5E60212C161F426671660F36CBB9E89B0B09E962781' | Out-Null
    Invoke-SmokeText 'apv-per-pixel-d3d11' 'd3d11' @('--width=320', '--height=180', '--frames=5', '--probe=apv', '--apv-per-pixel', '--deferred') @('apv_gpu active=1 volumes=1 resident=1 residentBricks=1 bricks=1 probes=64', 'resource-live live=0 leaked=0') | Out-Null
    Invoke-SmokeText 'apv-per-pixel-vulkan' 'vulkan' @('--width=320', '--height=180', '--frames=5', '--probe=apv', '--apv-per-pixel', '--deferred') @('apv_gpu active=1 volumes=1 resident=1 residentBricks=1 bricks=1 probes=64', 'resource-live live=0 leaked=0') | Out-Null
    Invoke-SmokeText 'apv-forward-d3d11' 'd3d11' @('--width=320', '--height=180', '--frames=5', '--probe=apv', '--apv-forward', '--apv-gradient') @('apv_gpu active=1 volumes=1 resident=1 residentBricks=1', 'forwardDraws=1', 'resource-live live=0 leaked=0') | Out-Null
    Invoke-SmokeText 'apv-forward-vulkan' 'vulkan' @('--width=320', '--height=180', '--frames=5', '--probe=apv', '--apv-forward', '--apv-gradient') @('apv_gpu active=1 volumes=1 resident=1 residentBricks=1', 'forwardDraws=1', 'resource-live live=0 leaked=0') | Out-Null
    Invoke-SmokeText 'apv-occlusion-forward-d3d11' 'd3d11' @('--width=320', '--height=180', '--frames=5', '--probe=apv', '--apv-forward', '--apv-occlusion') @('occlusion=1', 'forwardDraws=1', 'resource-live live=0 leaked=0') | Out-Null
    Invoke-SmokeText 'apv-occlusion-forward-vulkan' 'vulkan' @('--width=320', '--height=180', '--frames=5', '--probe=apv', '--apv-forward', '--apv-occlusion') @('occlusion=1', 'forwardDraws=1', 'resource-live live=0 leaked=0') | Out-Null
    Invoke-SmokeText 'apv-occlusion-deferred-d3d11' 'd3d11' @('--width=320', '--height=180', '--frames=5', '--probe=apv', '--apv-per-pixel', '--deferred', '--apv-occlusion') @('occlusion=1', 'deferred_active=1', 'resource-live live=0 leaked=0') | Out-Null
    Invoke-SmokeText 'apv-occlusion-deferred-vulkan' 'vulkan' @('--width=320', '--height=180', '--frames=5', '--probe=apv', '--apv-per-pixel', '--deferred', '--apv-occlusion') @('occlusion=1', 'deferred_active=1', 'resource-live live=0 leaked=0') | Out-Null
    Invoke-SmokeText 'apv-budget-reject-d3d11' 'd3d11' @('--width=160', '--height=90', '--frames=2', '--probe=apv', '--apv-per-pixel', '--deferred', '--apv-max-pool-bytes=1') @('apv_gpu active=0', 'resource-live live=0 leaked=0') | Out-Null
    Invoke-SmokeText 'apv-forward-material-d3d11' 'd3d11' @('--width=320', '--height=180', '--frames=5', '--probe=apv', '--apv-forward', '--texture-properties', '--normal-map', '--mask-map', '--double-sided') @('forwardDraws=1', 'resource-live live=0 leaked=0') | Out-Null
    Invoke-SmokeText 'apv-forward-material-vulkan' 'vulkan' @('--width=320', '--height=180', '--frames=5', '--probe=apv', '--apv-forward', '--texture-properties', '--normal-map', '--mask-map', '--double-sided') @('forwardDraws=1', 'resource-live live=0 leaked=0') | Out-Null
    Invoke-SmokeText 'apv-forward-alpha-d3d11' 'd3d11' @('--width=320', '--height=180', '--frames=5', '--probe=apv', '--apv-forward', '--alpha-clip', '--alpha-clip-alpha=0.4') @('forwardDraws=1', 'resource-live live=0 leaked=0') | Out-Null
    Invoke-SmokeText 'apv-forward-alpha-vulkan' 'vulkan' @('--width=320', '--height=180', '--frames=5', '--probe=apv', '--apv-forward', '--alpha-clip', '--alpha-clip-alpha=0.4') @('forwardDraws=1', 'resource-live live=0 leaked=0') | Out-Null
    Invoke-SmokeText 'apv-l2-d3d11' 'd3d11' @('--width=320', '--height=180', '--frames=5', '--probe=apv', '--apv-l2', '--apv-per-pixel', '--apv-gradient', '--deferred') @('apv_gpu active=1', 'bytes=9216', 'resource-live live=0 leaked=0') | Out-Null
    Invoke-SmokeText 'apv-l2-vulkan' 'vulkan' @('--width=320', '--height=180', '--frames=5', '--probe=apv', '--apv-l2', '--apv-per-pixel', '--apv-gradient', '--deferred') @('apv_gpu active=1', 'bytes=9216', 'resource-live live=0 leaked=0') | Out-Null
    Invoke-SmokeText 'apv-bias-d3d11' 'd3d11' @('--width=320', '--height=180', '--frames=5', '--probe=apv', '--apv-forward', '--apv-gradient', '--apv-normal-bias=1', '--apv-view-bias=1') @('apv_bias normal=1.000 view=1.000 scale=0', 'forwardDraws=1', 'resource-live live=0 leaked=0') | Out-Null
    Invoke-SmokeText 'apv-bias-vulkan' 'vulkan' @('--width=320', '--height=180', '--frames=5', '--probe=apv', '--apv-forward', '--apv-gradient', '--apv-normal-bias=1', '--apv-view-bias=1') @('apv_bias normal=1.000 view=1.000 scale=0', 'forwardDraws=1', 'resource-live live=0 leaked=0') | Out-Null
    Invoke-SmokeText 'apv-bias-scale-d3d11' 'd3d11' @('--width=320', '--height=180', '--frames=5', '--probe=apv', '--apv-forward', '--apv-gradient', '--apv-normal-bias=1', '--apv-view-bias=1', '--apv-bias-scale') @('apv_bias normal=1.000 view=1.000 scale=1', 'forwardDraws=1', 'resource-live live=0 leaked=0') | Out-Null
    Invoke-SmokeText 'apv-sky-d3d11' 'd3d11' @('--width=320', '--height=180', '--frames=5', '--probe=apv', '--apv-forward', '--apv-gradient', '--apv-sky') @('apv_sky occlusion=1 direction=0', 'forwardDraws=1', 'resource-live live=0 leaked=0') | Out-Null
    Invoke-SmokeText 'apv-sky-direction-d3d11' 'd3d11' @('--width=320', '--height=180', '--frames=5', '--probe=apv', '--apv-forward', '--apv-gradient', '--apv-sky', '--apv-sky-direction') @('apv_sky occlusion=1 direction=1', 'forwardDraws=1', 'resource-live live=0 leaked=0') | Out-Null
    Invoke-SmokeText 'apv-sky-direction-vulkan' 'vulkan' @('--width=320', '--height=180', '--frames=5', '--probe=apv', '--apv-forward', '--apv-gradient', '--apv-sky', '--apv-sky-direction') @('apv_sky occlusion=1 direction=1', 'forwardDraws=1', 'resource-live live=0 leaked=0') | Out-Null
    Invoke-SmokeText 'apv-sky-direction-deferred-d3d11' 'd3d11' @('--width=320', '--height=180', '--frames=5', '--probe=apv', '--apv-per-pixel', '--deferred', '--apv-gradient', '--apv-sky', '--apv-sky-direction') @('apv_sky occlusion=1 direction=1', 'resource-live live=0 leaked=0') | Out-Null

    Invoke-SmokeText 'apv-brick-blend-d3d11' 'd3d11' @('--width=320', '--height=180', '--frames=5', '--probe=apv', '--apv-forward', '--apv-brick-blend') @('apv_brick_blend fixture=1 blend=1', 'forwardDraws=1', 'resource-live live=0 leaked=0') | Out-Null
    Invoke-SmokeText 'apv-brick-blend-off-d3d11' 'd3d11' @('--width=320', '--height=180', '--frames=5', '--probe=apv', '--apv-forward', '--apv-brick-blend', '--apv-no-brick-blend') @('apv_brick_blend fixture=1 blend=0', 'forwardDraws=1', 'resource-live live=0 leaked=0') | Out-Null
    Invoke-SmokeText 'apv-brick-blend-vulkan' 'vulkan' @('--width=320', '--height=180', '--frames=5', '--probe=apv', '--apv-forward', '--apv-brick-blend') @('apv_brick_blend fixture=1 blend=1', 'forwardDraws=1', 'resource-live live=0 leaked=0') | Out-Null
    Invoke-SmokeText 'apv-brick-blend-deferred-d3d11' 'd3d11' @('--width=320', '--height=180', '--frames=5', '--probe=apv', '--apv-per-pixel', '--deferred', '--apv-brick-blend') @('apv_brick_blend fixture=1 blend=1', 'resource-live live=0 leaked=0') | Out-Null

    Invoke-SmokeText 'apv-multi-cell-d3d11' 'd3d11' @('--width=320', '--height=180', '--frames=5', '--probe=apv', '--apv-per-pixel', '--deferred', '--apv-multi-cell') @('apv_multi_cell fixture=1', 'resource-live live=0 leaked=0') | Out-Null
    Invoke-SmokeText 'apv-multi-cell-vulkan' 'vulkan' @('--width=320', '--height=180', '--frames=5', '--probe=apv', '--apv-per-pixel', '--deferred', '--apv-multi-cell') @('apv_multi_cell fixture=1', 'resource-live live=0 leaked=0') | Out-Null
    Invoke-SmokeText 'apv-debug-level-d3d11' 'd3d11' @('--width=320', '--height=180', '--frames=5', '--probe=apv', '--apv-per-pixel', '--deferred', '--apv-debug=level') @('apv_debug view=0', 'resource-live live=0 leaked=0') | Out-Null
    Invoke-SmokeText 'apv-debug-validity-d3d11' 'd3d11' @('--width=320', '--height=180', '--frames=5', '--probe=apv', '--apv-per-pixel', '--deferred', '--apv-debug=validity') @('apv_debug view=1', 'resource-live live=0 leaked=0') | Out-Null
    Invoke-SmokeText 'apv-debug-sky-d3d11' 'd3d11' @('--width=320', '--height=180', '--frames=5', '--probe=apv', '--apv-per-pixel', '--deferred', '--apv-sky', '--apv-debug=sky') @('apv_debug view=2', 'resource-live live=0 leaked=0') | Out-Null
    Invoke-SmokeText 'apv-debug-level-vulkan' 'vulkan' @('--width=320', '--height=180', '--frames=5', '--probe=apv', '--apv-per-pixel', '--deferred', '--apv-debug=level') @('apv_debug view=0', 'resource-live live=0 leaked=0') | Out-Null
    Invoke-SmokeText 'apv-streaming-d3d11' 'd3d11' @('--width=320', '--height=180', '--frames=16', '--probe=apv', '--apv-per-pixel', '--apv-streaming', '--deferred') @('apv_streaming revision=10 loads=5 unloads=4 loadedCells=1 stage=10 residentBricks=1 slots=1', 'resource-live live=0 leaked=0') | Out-Null
    Invoke-SmokeText 'apv-streaming-vulkan' 'vulkan' @('--width=320', '--height=180', '--frames=16', '--probe=apv', '--apv-per-pixel', '--apv-streaming', '--deferred') @('apv_streaming revision=10 loads=5 unloads=4 loadedCells=1 stage=10 residentBricks=1 slots=1', 'resource-live live=0 leaked=0') | Out-Null
    Invoke-SmokeText 'apv-stress-cycle-d3d11' 'd3d11' @('--width=320', '--height=180', '--frames=6', '--probe=apv', '--apv-per-pixel', '--deferred', '--apv-stress=16', '--apv-stress-cycle') @('apv_stress_result cells=16', 'reuses=8 defrags=2', 'resource-live live=0 leaked=0') | Out-Null
    Invoke-SmokeText 'stream-switch-1m-d3d11' 'd3d11' @('--width=320', '--height=180', '--frames=3', '--stream-test=1000000') @('stream_switch chunks=2 instances=1000000 live_slots=1000000 batch_live=1000000', 'stream_assets leases=2 mesh_refs=2 material_refs=2', 'stream_cleanup entities=0 live_slots=0', 'stream_cleanup_assets leases=0 mesh_refs=1 material_refs=1') | Out-Null
    Invoke-SmokeText 'stream-switch-1m-vulkan' 'vulkan' @('--width=320', '--height=180', '--frames=3', '--stream-test=1000000') @('stream_switch chunks=2 instances=1000000 live_slots=1000000 batch_live=1000000', 'stream_assets leases=2 mesh_refs=2 material_refs=2', 'stream_cleanup entities=0 live_slots=0', 'stream_cleanup_assets leases=0 mesh_refs=1 material_refs=1') | Out-Null
    Invoke-SmokeText 'stream-pack-d3d11' 'd3d11' @('--width=320', '--height=180', '--frames=4', '--stream-pack-test=1000') @('stream_cleanup_gpu mesh_uploads=2 mesh_releases=2 material_releases=2 texture_releases=2', 'stream_cleanup_assets leases=0 mesh_refs=1 material_refs=1') | Out-Null
    Invoke-SmokeText 'stream-pack-vulkan' 'vulkan' @('--width=320', '--height=180', '--frames=4', '--stream-pack-test=1000') @('stream_cleanup_gpu mesh_uploads=2 mesh_releases=2 material_releases=2 texture_releases=2', 'stream_cleanup_assets leases=0 mesh_refs=1 material_refs=1') | Out-Null
    Invoke-SmokeText 'stream-lightmap-d3d11' 'd3d11' @('--width=320', '--height=180', '--frames=4', '--stream-test=1000', '--stream-lightmap') @('stream_lightmap chunks=1 sets=1 color_layers=1', 'stream_cleanup_lightmaps sets=0 color_layers=0') | Out-Null
    Invoke-SmokeText 'stream-lightmap-vulkan' 'vulkan' @('--width=320', '--height=180', '--frames=4', '--stream-test=1000', '--stream-lightmap') @('stream_lightmap chunks=1 sets=1 color_layers=1', 'stream_cleanup_lightmaps sets=0 color_layers=0') | Out-Null
    Invoke-SmokeText 'stream-lightmap-layout-d3d11' 'd3d11' @('--width=320', '--height=180', '--frames=4', '--stream-test=1000', '--stream-lightmap', '--stream-lightmap-layout') @('stream_lightmap chunks=1 sets=1 color_layers=1', 'stream_cleanup_lightmaps sets=0 color_layers=0') | Out-Null
    Invoke-SmokeText 'stream-lightmap-layout-vulkan' 'vulkan' @('--width=320', '--height=180', '--frames=4', '--stream-test=1000', '--stream-lightmap', '--stream-lightmap-layout') @('stream_lightmap chunks=1 sets=1 color_layers=1', 'stream_cleanup_lightmaps sets=0 color_layers=0') | Out-Null
    Invoke-SmokeText 'stream-lightmap-layout-deferred-d3d11' 'd3d11' @('--width=320', '--height=180', '--frames=4', '--deferred', '--stream-test=1000', '--stream-lightmap', '--stream-lightmap-layout') @('stream_lightmap chunks=1 sets=1 color_layers=1', 'stream_cleanup_lightmaps sets=0 color_layers=0') | Out-Null
    Invoke-SmokeText 'stream-lightmap-layout-deferred-vulkan' 'vulkan' @('--width=320', '--height=180', '--frames=4', '--deferred', '--stream-test=1000', '--stream-lightmap', '--stream-lightmap-layout') @('stream_lightmap chunks=1 sets=1 color_layers=1', 'stream_cleanup_lightmaps sets=0 color_layers=0') | Out-Null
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
