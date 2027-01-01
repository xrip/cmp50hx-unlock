# build-windows.ps1 — build the three Go tools + bundle the EFI and BYOVD
# runtime into a single ZIP. Run locally with PowerShell 7+ on Windows
# or Linux (pwsh + Go 1.23+); the GitHub Actions release workflow does
# the same on windows-2022.
#
# Usage:
#   pwsh tools/build-windows.ps1 -Source . -Out cmp50hx-unlock-windows.zip
#   pwsh tools/build-windows.ps1 -Source . -Out .\build\cmp50hx.zip -Version v1.1.23
#   pwsh tools/build-windows.ps1 -Source . -Out x.zip -SkipGo    # skip Go build (debug)

[CmdletBinding()]
param(
    [Parameter(Mandatory = $true)]  [string]$Source,
    [Parameter(Mandatory = $true)]  [string]$Out,
    [string]$Version = '',
    [switch]$SkipGo = $false
)
$ErrorActionPreference = 'Stop'
Set-StrictMode -Version Latest

function Req([string]$name) {
    if (-not (Get-Command $name -ErrorAction SilentlyContinue)) {
        throw "missing required tool: $name"
    }
}

Req pwsh
if (-not $SkipGo) { Req go }

$Source = (Resolve-Path $Source).Path
if (-not $Version) {
    $described = & git -C $Source describe --tags --always --dirty 2>$null
    if ($LASTEXITCODE -eq 0 -and $described) { $Version = $described.Trim() }
    else { $Version = 'dev' }
}
Write-Host ">> package version: $Version" -ForegroundColor Cyan
$OutPath = if ([System.IO.Path]::IsPathRooted($Out)) { $Out } else { Join-Path (Get-Location) $Out }
$OutAbs = [System.IO.Path]::GetFullPath($OutPath)
$Stage = Join-Path ([System.IO.Path]::GetTempPath()) ("cmp50hx-win-stage-" + [guid]::NewGuid().ToString('N').Substring(0,8))
New-Item -ItemType Directory -Force -Path $Stage | Out-Null

function Remove-RecurseSafe([string]$p) {
    $full = [System.IO.Path]::GetFullPath($p)
    $tempRoot = [System.IO.Path]::GetFullPath([System.IO.Path]::GetTempPath())
    if (-not $full.StartsWith($tempRoot, [System.StringComparison]::OrdinalIgnoreCase) -or
        -not ([System.IO.Path]::GetFileName($full).StartsWith('cmp50hx-win-stage-', [System.StringComparison]::OrdinalIgnoreCase))) {
        throw "refusing to remove unexpected staging path: $full"
    }
    if (Test-Path -LiteralPath $full) { Remove-Item -LiteralPath $full -Recurse -Force }
}

try {
    if (-not $SkipGo) {
        # 0. Sync the EFI binary + BYOVD drivers into the Go embed path
        #    so `//go:embed embed/*` picks them up. The embed dir is not
        #    tracked in git (.gitignore) — efi-unlock/50HXUNLK.EFI and
        #    efi-unlock-windows/gen2/drivers/*.{sys} are the sources of
        #    truth. Without this step `go build` would fail with "no
        #    matching files found" or — if only the EFI is missing — the
        #    resulting installer would silently ship with no embedded
        #    payload (the long-standing issue #24 driver copy failures).
        $efiSrc = Join-Path $Source 'efi-unlock/50HXUNLK.EFI'
        if (-not (Test-Path $efiSrc)) {
            throw "missing efi-unlock/50HXUNLK.EFI - run 'bash efi-unlock/build.sh --codec-rt' first"
        }
        $embedDir = Join-Path $Source 'efi-unlock-windows/tools/inst50hx/embed'
        New-Item -ItemType Directory -Force -Path $embedDir | Out-Null
        Copy-Item -Force $efiSrc (Join-Path $embedDir '50HXUNLK.EFI')
        $hash = (Get-FileHash $efiSrc -Algorithm SHA256).Hash
        Write-Host ">> synced embed EFI sha256: $hash" -ForegroundColor Cyan

        # Sync BYOVD drivers (ThrottleStop.sys + WinRing0x64.sys). These
        # live in efi-unlock-windows/gen2/drivers/ in source and need to
        # be at the top level of inst50hx/embed/ for `//go:embed embed/*`
        # to match — Go's `embed/*` does not recurse into subdirs by
        # default, and the Go code reads them as "embed/<filename>".
        $drvSrc = Join-Path $Source 'efi-unlock-windows/gen2/drivers'
        if (-not (Test-Path $drvSrc)) {
            throw "missing efi-unlock-windows/gen2/drivers/ (BYOVD runtime)"
        }
        foreach ($drv in 'ThrottleStop.sys', 'WinRing0x64.sys') {
            $src = Join-Path $drvSrc $drv
            if (-not (Test-Path $src)) {
                throw "missing $src (BYOVD runtime)"
            }
            Copy-Item -Force $src (Join-Path $embedDir $drv)
            $drvHash = (Get-FileHash $src -Algorithm SHA256).Hash
            Write-Host ">> synced embed $drv sha256: $drvHash" -ForegroundColor Cyan
        }

        # Idle-power daemon (started by the installer after Gen3 training)
        $pstatedSrc = Join-Path $Source 'efi-unlock-windows/pstated/nvidia-pstated.exe'
        if (-not (Test-Path $pstatedSrc)) {
            throw "missing efi-unlock-windows/pstated/nvidia-pstated.exe (idle daemon)"
        }
        Copy-Item -Force $pstatedSrc (Join-Path $embedDir 'nvidia-pstated.exe')
        $pstatedHash = (Get-FileHash $pstatedSrc -Algorithm SHA256).Hash
        Write-Host ">> synced embed nvidia-pstated.exe sha256: $pstatedHash" -ForegroundColor Cyan

        # 1. Regenerate the resource so the installer file version matches this release.
        $winresSrc = Join-Path $Source 'efi-unlock-windows/tools/winres_gen'
        $winresOut = Join-Path $Stage 'winres_gen.exe'
        Write-Host ">> building winres_gen" -ForegroundColor Cyan
        Push-Location $winresSrc
        try { go build -o $winresOut . } finally { Pop-Location }
        if ($LASTEXITCODE -ne 0) { throw "winres_gen build failed with exit code $LASTEXITCODE" }
        Write-Host ">> generating rsrc_windows_amd64.syso" -ForegroundColor Cyan
        & $winresOut (Join-Path $Source 'efi-unlock-windows/tools/inst50hx/rsrc_windows_amd64.syso')
        if ($LASTEXITCODE -ne 0) { throw "winres_gen failed with exit code $LASTEXITCODE" }
        Remove-Item -LiteralPath $winresOut -Force

        # 2. three Go tools (-H=windowsgui so no console window)
        $ldflags = '-H=windowsgui -s -w'
        $tools = @(
            @{ Name = '50HXInstaller.exe';   Dir = 'efi-unlock-windows/tools/inst50hx' },
            @{ Name = '50HXUninstaller.exe'; Dir = 'efi-unlock-windows/tools/uninstall50x' },
            @{ Name = '50HXCheck.exe';       Dir = 'efi-unlock-windows/tools/check50x' }
        )
        foreach ($t in $tools) {
            Write-Host ">> building $($t.Name)" -ForegroundColor Cyan
            Push-Location (Join-Path $Source $t.Dir)
            try {
                go build -a -trimpath "-ldflags=$ldflags" -o (Join-Path $Stage $t.Name) .
                if ($LASTEXITCODE -ne 0) { throw "go build failed for $($t.Name) with exit code $LASTEXITCODE" }
            } finally { Pop-Location }
        }
    } else {
        # When skipping the Go build, expect pre-built tools at expected paths.
        foreach ($name in '50HXInstaller.exe','50HXUninstaller.exe','50HXCheck.exe') {
            $candidates = @(
                (Join-Path $Source "artifacts/windows-stage/$name"),
                (Join-Path $Source "tools/inst50hx/$name"),
                (Join-Path $Source "tools/uninstall50x/$name"),
                (Join-Path $Source "tools/check50x/$name")
            )
            $found = $candidates | Where-Object { Test-Path $_ } | Select-Object -First 1
            if (-not $found) { throw "SkipGo: $name not found in any expected path" }
            Copy-Item -Force $found (Join-Path $Stage $name)
        }
    }

    # 3. bundle: copy Gen2 BYOVD runtime + EFI + docs
    Write-Host ">> bundling runtime + EFI + docs" -ForegroundColor Cyan
    $gen2Src = Join-Path $Source 'efi-unlock-windows/gen2'
    if (Test-Path $gen2Src) {
        Copy-Item -Recurse -Force (Join-Path $gen2Src '*') $Stage
    } else {
        throw "missing gen2/ (BYOVD runtime)"
    }
    $efiSrc = Join-Path $Source 'efi-unlock/50HXUNLK.EFI'
    if (-not (Test-Path $efiSrc)) {
        Write-Host ">> warning: efi-unlock/50HXUNLK.EFI missing - run make efi first" -ForegroundColor Yellow
    } else {
        Copy-Item -Force $efiSrc (Join-Path $Stage '50HXUNLK.EFI')
        $hash = (Get-FileHash $efiSrc -Algorithm SHA256).Hash
        Write-Host "   embedded EFI sha256: $hash"
        "$hash  50HXUNLK.EFI" | Set-Content -NoNewline (Join-Path $Stage '50HXUNLK.EFI.sha256')
    }
    if (Test-Path (Join-Path $Source 'efi-unlock-windows/README.md')) {
        Copy-Item -Force (Join-Path $Source 'efi-unlock-windows/README.md') (Join-Path $Stage 'README.md')
    }
    foreach ($name in 'LICENSE') {
        foreach ($dir in @('CMP40HX-Unlock','.')) {
            $p = Join-Path $Source "$dir/$name"
            if (Test-Path $p) {
                Copy-Item -Force $p (Join-Path $Stage "LICENSE-$dir")
                break
            }
        }
    }

    # 4. ZIP it
    Write-Host ">> creating $OutAbs" -ForegroundColor Cyan
    $OutDir = Split-Path -Parent $OutAbs
    if ($OutDir -and -not (Test-Path $OutDir)) {
        New-Item -ItemType Directory -Force -Path $OutDir | Out-Null
    }
    if (Test-Path $OutAbs) { Remove-Item $OutAbs }
    Compress-Archive -Path (Join-Path $Stage '*') -DestinationPath $OutAbs -CompressionLevel Optimal
    $sha = (Get-FileHash $OutAbs -Algorithm SHA256).Hash
    "$sha  $(Split-Path -Leaf $OutAbs)" | Set-Content -NoNewline "$OutAbs.sha256"
    Write-Host "wrote $OutAbs ($((Get-Item $OutAbs).Length) bytes) sha256=$sha" -ForegroundColor Green
}
finally {
    if (Test-Path $Stage) { Remove-RecurseSafe $Stage }
}
