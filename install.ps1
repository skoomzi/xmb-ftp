<#
.SYNOPSIS
  Install XMB FTP (the pspftpd.prx XMB plugin) on the PSP over USB or over Wi-Fi, or read its step logs.

.EXAMPLE
  .\install.ps1 -Drive E:                      # USB: copy the plugin, verify, eject
  .\install.ps1 -Drive E: -EnablePlugin        # ...and add it to SEPLUGINS/PLUGINS.TXT (xmb line)
  .\install.ps1 -Ftp 10.42.0.22                # the same over Wi-Fi (Connect to FTP page open on the PSP)
  .\install.ps1 -Ftp 10.42.0.22 -Icons C:\x    # ...plus icon.rco and sysconf.rco from C:\x (tools/*.py output)
  .\install.ps1 -Drive E: -Steps               # print the plugin's step logs (this start and the previous)
  .\install.ps1 -Ftp 10.42.0.22 -Steps

.NOTES
  Everything the plugin uses on the PSP lives in SEPLUGINS: the plugin (SEPLUGINS/pspftpd.prx) and its
  folder SEPLUGINS/xmb-ftp (step logs, icon.rco, sysconf.rco, boot marker, copies of the XMB's own files).
  Standalone: independent of the PSP FTP app (D:\Projects\pspcal\pspftp). Build first, in WSL:
    wsl -d Ubuntu -e bash -lc 'cd /mnt/d/Projects/xmb-ftp && make'
  Every file is verified against the build (over Wi-Fi: uploaded as <name>.new, read back, then swapped in).
  PLUGINS.TXT is backed up as PLUGINS.TXT.bak first. The plugin loads at the next XMB start (restart the PSP).
  If the XMB ever fails to start with the plugin: hold START while powering on (ARK skips plugins), then set
  the pspftpd line in PLUGINS.TXT to off.
#>
[CmdletBinding(DefaultParameterSetName = "usb")]
param(
    [Parameter(ParameterSetName = "usb", Mandatory)] [string]$Drive,
    [Parameter(ParameterSetName = "usb")] [switch]$NoEject,
    [Parameter(ParameterSetName = "ftp", Mandatory)] [string]$Ftp,
    [switch]$EnablePlugin,
    [string]$Icons,
    [switch]$Steps
)
$ErrorActionPreference = "Stop"

$files = @(
    @{ Src = "pspftpd.prx";      Dst = "SEPLUGINS/pspftpd.prx" }
)
if ($Icons) {
    foreach ($n in "icon.rco", "sysconf.rco") {
        $files += @{ Src = (Resolve-Path (Join-Path $Icons $n)).Path; Dst = "SEPLUGINS/xmb-ftp/$n" }
    }
}
$stepLogs   = @("SEPLUGINS/xmb-ftp/ftpd.txt", "SEPLUGINS/xmb-ftp/ftpd_prev.txt")
$pluginsTxt = "SEPLUGINS/PLUGINS.TXT"
$pluginLine = "xmb, ms0:/SEPLUGINS/pspftpd.prx, on"

function Get-Hash([string]$p) { (Get-FileHash $p -Algorithm SHA256).Hash }

function Add-PluginLine([string[]]$lines) {
    # returns $null when the plugin is already listed (any state), else the new lines
    if ($lines | Where-Object { $_ -match "^\s*(xmb|vsh)\s*,\s*ms0:/SEPLUGINS/pspftpd\.prx\s*," }) { return $null }
    return @($lines) + $pluginLine
}

foreach ($f in $files) {
    $f.Src = if ([IO.Path]::IsPathRooted($f.Src)) { $f.Src } else { Join-Path $PSScriptRoot $f.Src }
    if (-not $Steps -and -not (Test-Path $f.Src)) {
        throw "Missing $($f.Src). Build first (Get-Help .\install.ps1 -Full)."
    }
}

# ---------------------------------------------------------------- USB
if ($PSCmdlet.ParameterSetName -eq "usb") {
    $Drive = $Drive.TrimEnd("\").TrimEnd(":") + ":"
    if (-not (Test-Path "$Drive\PSP")) { throw "$Drive doesn't look like the PSP's memory stick (no PSP folder). Is USB mode on?" }

    if ($Steps) {
        foreach ($s in $stepLogs) {
            $p = Join-Path $Drive ($s -replace "/", "\")
            Write-Host "==== $s"
            if (Test-Path $p) { Get-Content $p } else { Write-Host "(not there yet)" }
        }
        return
    }

    foreach ($f in $files) {
        $src = $f.Src
        $dst = Join-Path $Drive ($f.Dst -replace "/", "\")
        New-Item -ItemType Directory -Force (Split-Path $dst) | Out-Null
        $bytes = [IO.File]::ReadAllBytes($src)
        $fs = [IO.FileStream]::new($dst, [IO.FileMode]::Create, [IO.FileAccess]::Write,
                                   [IO.FileShare]::None, 65536, [IO.FileOptions]::WriteThrough)
        try { $fs.Write($bytes, 0, $bytes.Length); $fs.Flush($true) } finally { $fs.Dispose() }
        if ((Get-Hash $src) -ne (Get-Hash $dst)) { throw "Verification failed for $($f.Dst). Don't leave USB mode; run the install again." }
        Write-Host "copied  $($f.Dst)  ($($bytes.Length) bytes, verified)"
    }
    if ($EnablePlugin) {
        $txt = Join-Path $Drive ($pluginsTxt -replace "/", "\")
        $lines = @(if (Test-Path $txt) { Get-Content $txt })
        $new = Add-PluginLine $lines
        if ($new) {
            if (Test-Path $txt) { Copy-Item $txt "$txt.bak" -Force; Write-Host "backup  $pluginsTxt.bak" }
            [IO.File]::WriteAllText($txt, (($new -join "`r`n") + "`r`n"))
            Write-Host "enabled the plugin in $pluginsTxt ($pluginLine)"
        } else { Write-Host "the plugin is already listed in $pluginsTxt (left as is)" }
    }
    if ($NoEject) { Write-Host "`nDone. Eject the drive in Windows before leaving USB mode."; return }
    Write-Host "`nEjecting $Drive ..."
    $item = (New-Object -ComObject Shell.Application).Namespace(17).ParseName("$Drive\")
    if ($item) { $item.InvokeVerb("Eject") }
    for ($i = 0; $i -lt 40; $i++) {
        Start-Sleep -Milliseconds 250
        if (-not (Test-Path "$Drive\PSP")) { Write-Host "Done. $Drive ejected. You can leave USB mode now."; return }
    }
    Write-Warning "$Drive did not eject. Eject it in Windows and wait for 'Safe to remove' before leaving USB mode."
    return
}

# ---------------------------------------------------------------- Wi-Fi
$curl = (Get-Command curl.exe -ErrorAction Stop).Source
$base = "ftp://" + ($Ftp -replace "^ftp://", "").TrimEnd("/")
$tmp  = Join-Path ([IO.Path]::GetTempPath()) ("xmbftp-" + [guid]::NewGuid().ToString("N"))
New-Item -ItemType Directory -Force $tmp | Out-Null

function Invoke-Ftp([string[]]$curlArgs, [string]$what) {
    $out = & $curl --silent --show-error --connect-timeout 10 --max-time 180 @curlArgs 2>&1
    if ($LASTEXITCODE -ne 0) { throw "$what failed (curl exit $LASTEXITCODE): $out" }
}
function Get-FtpFile([string]$path) {
    $local = Join-Path $tmp ([guid]::NewGuid().ToString("N"))
    & $curl --silent --connect-timeout 10 --max-time 180 --fail -o $local "$base/$path" 2>$null
    if ($LASTEXITCODE -ne 0 -or -not (Test-Path $local)) { return $null }
    return $local
}
function Send-Verified([string]$src, [string]$dst) {
    # upload as .new, read back, swap in, read back again
    $new = "$dst.new"
    Invoke-Ftp @("--ftp-create-dirs", "-T", $src, "$base/$new") "Uploading $new"
    $got = Get-FtpFile $new
    if (-not $got -or (Get-Hash $got) -ne (Get-Hash $src)) {
        Invoke-Ftp @("-Q", "*DELE /$new", "--list-only", "$base/") "Removing $new"
        throw "Verification failed for ${new}; the old $dst was left in place."
    }
    Invoke-Ftp @("-Q", "*DELE /$dst", "-Q", "RNFR /$new", "-Q", "RNTO /$dst", "--list-only", "$base/") "Replacing $dst"
    $got = Get-FtpFile $dst
    if (-not $got -or (Get-Hash $got) -ne (Get-Hash $src)) { throw "After the swap, $dst does not match. Run the install again." }
}

try {
    Invoke-Ftp @("--list-only", "$base/") "Connecting to $base"
    if ($Steps) {
        foreach ($s in $stepLogs) {
            Write-Host "==== $s"
            $p = Get-FtpFile $s
            if ($p) { Get-Content $p } else { Write-Host "(not there yet)" }
        }
        return
    }
    foreach ($f in $files) {
        $src = $f.Src
        Send-Verified $src $f.Dst
        Write-Host "uploaded $($f.Dst)  ($((Get-Item $src).Length) bytes, verified)"
    }
    if ($EnablePlugin) {
        $p = Get-FtpFile $pluginsTxt
        $lines = @(if ($p) { Get-Content $p })
        $new = Add-PluginLine $lines
        if ($new) {
            if ($p) {
                Send-Verified $p "$pluginsTxt.bak"
                Write-Host "backup   $pluginsTxt.bak"
            }
            $local = Join-Path $tmp "PLUGINS.TXT"
            [IO.File]::WriteAllText($local, (($new -join "`r`n") + "`r`n"))
            Send-Verified $local $pluginsTxt
            Write-Host "enabled the plugin in $pluginsTxt ($pluginLine)"
        } else { Write-Host "the plugin is already listed in $pluginsTxt (left as is)" }
    }
    Write-Host "`nDone. The plugin loads at the next XMB start: restart the PSP."
} finally {
    Remove-Item -Recurse -Force $tmp -ErrorAction SilentlyContinue
}
