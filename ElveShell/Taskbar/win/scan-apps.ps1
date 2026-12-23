param([string]$IconDir)
# Lists Start Menu shortcuts and Store apps as JSON; extracts one PNG icon per shortcut into $IconDir.
$ErrorActionPreference = 'SilentlyContinue'
Add-Type -AssemblyName System.Drawing
New-Item -ItemType Directory -Force -Path $IconDir | Out-Null
$roots = @("$env:ProgramData\Microsoft\Windows\Start Menu\Programs", "$env:APPDATA\Microsoft\Windows\Start Menu\Programs")
$sh = New-Object -ComObject WScript.Shell
$md5 = [System.Security.Cryptography.MD5]::Create()
$seen = @{}
$out = New-Object System.Collections.ArrayList
foreach ($r in $roots) {
  Get-ChildItem -LiteralPath $r -Recurse -Filter *.lnk | ForEach-Object {
    $name = $_.BaseName
    if ($name -match '(?i)uninstall|readme|release notes|^help$' -or $seen.ContainsKey($name.ToLower())) { return }
    $l = $sh.CreateShortcut($_.FullName)
    $target = $l.TargetPath
    $src = if ($target -and (Test-Path -LiteralPath $target)) { $target } else { $_.FullName }
    $key = ([BitConverter]::ToString($md5.ComputeHash([Text.Encoding]::UTF8.GetBytes($_.FullName)))).Replace('-', '').ToLower()
    $png = Join-Path $IconDir "$key.png"
    if (-not (Test-Path -LiteralPath $png)) {
      try { $ico = [System.Drawing.Icon]::ExtractAssociatedIcon($src); $bmp = $ico.ToBitmap(); $bmp.Save($png, [System.Drawing.Imaging.ImageFormat]::Png); $bmp.Dispose() } catch {}
    }
    $seen[$name.ToLower()] = 1
    [void]$out.Add([pscustomobject]@{
      id = $name; name = $name; kind = 'lnk'; lnk = $_.FullName; target = $target; args = $l.Arguments; cwd = $l.WorkingDirectory
      exe = $(if ($target) { [IO.Path]::GetFileNameWithoutExtension($target) } else { '' })
      icon = $(if (Test-Path -LiteralPath $png) { $png } else { '' })
    })
  }
}
Get-StartApps | Where-Object { $_.AppID -match '!' -and -not $seen.ContainsKey($_.Name.ToLower()) } | ForEach-Object {
  [void]$out.Add([pscustomobject]@{ id = $_.Name; name = $_.Name; kind = 'uwp'; aumid = $_.AppID; exe = ''; icon = '' })
}
ConvertTo-Json -Compress -InputObject @($out)
