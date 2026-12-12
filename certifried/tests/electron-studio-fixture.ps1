<#
  Electron Studio's settings folder (%APPDATA%\CertiFried Studio) as the app's one-time import (Studio Task 2.4,
  desktop/studio/src/engine/import-electron.js) reads it. Dot-sourced by installer-test.ps1 (Task 2.12); writes only
  into the folder it is given.

  New-ElectronStudioFixture -Dir <folder> returns @{ Secrets = @{ <name> = <plain text> }; MasterVolume; Theme; Sound }
    settings.json  a few values the import must bring over (sound.masterVolume, app.theme), unpaired (no device.id),
                   so the app never contacts a server with it
    Local State    os_crypt.encrypted_key: base64("DPAPI" + DPAPI(current user) of a random 32-byte AES key), as Chromium
                   writes it on Windows
    secrets.json   config.js's format { <name>: { v: 2, scheme: 'dpapi', data: base64(value) } } where each value is
                   Electron safeStorage's "v10" + 12-byte nonce + AES-256-GCM ciphertext + 16-byte tag under that key.
                   Random values for secrets of local integrations only (Stream Deck, VTube Studio), all off.
    Sounds\        one small file
  Needs PowerShell 7 (.NET AesGcm).
#>
Set-StrictMode -Version 3

function New-ElectronStudioFixture([Parameter(Mandatory = $true)] [string] $Dir) {
    if (-not ('System.Security.Cryptography.AesGcm' -as [type])) { throw 'New-ElectronStudioFixture needs PowerShell 7 (System.Security.Cryptography.AesGcm)' }
    if (-not ('System.Security.Cryptography.ProtectedData' -as [type])) { Add-Type -AssemblyName System.Security.Cryptography.ProtectedData }
    $utf8 = [System.Text.UTF8Encoding]::new($false)
    $rng = [System.Security.Cryptography.RandomNumberGenerator]
    New-Item -ItemType Directory -Force -Path (Join-Path $Dir 'Sounds') | Out-Null

    $key = [byte[]]::new(32)
    $rng::Fill($key)
    $sealed = [System.Security.Cryptography.ProtectedData]::Protect($key, $null, [System.Security.Cryptography.DataProtectionScope]::CurrentUser)
    $localState = @{ os_crypt = @{ encrypted_key = [Convert]::ToBase64String([byte[]]([System.Text.Encoding]::ASCII.GetBytes('DPAPI') + $sealed)) } }
    [System.IO.File]::WriteAllText((Join-Path $Dir 'Local State'), ($localState | ConvertTo-Json -Compress), $utf8)

    $plain = [ordered]@{}
    foreach ($name in @('streamdeckToken', 'dev:vts:token')) {
        $bytes = [byte[]]::new(16)
        $rng::Fill($bytes)
        $plain[$name] = 'cf-fixture-' + [Convert]::ToHexString($bytes).ToLowerInvariant()
    }
    $gcm = [System.Security.Cryptography.AesGcm]::new($key, 16)
    $secrets = [ordered]@{}
    try {
        foreach ($name in $plain.Keys) {
            $pt = $utf8.GetBytes($plain[$name])
            $nonce = [byte[]]::new(12)
            $rng::Fill($nonce)
            $ct = [byte[]]::new($pt.Length)
            $tag = [byte[]]::new(16)
            $gcm.Encrypt($nonce, $pt, $ct, $tag)
            $blob = [byte[]]([System.Text.Encoding]::ASCII.GetBytes('v10') + $nonce + $ct + $tag)
            $secrets[$name] = [ordered]@{ v = 2; scheme = 'dpapi'; data = [Convert]::ToBase64String($blob) }
        }
    }
    finally {
        $gcm.Dispose()
        [Array]::Clear($key, 0, $key.Length)
    }
    [System.IO.File]::WriteAllText((Join-Path $Dir 'secrets.json'), ($secrets | ConvertTo-Json -Compress), $utf8)

    $settings = [ordered]@{
        sound   = [ordered]@{ outputDeviceId = 'default'; outputDeviceLabel = ''; masterVolume = 37 }
        app     = [ordered]@{ theme = 'light'; startWithWindows = $false }
        voice   = [ordered]@{ enabled = $false }
        hotkeys = @()
    }
    [System.IO.File]::WriteAllText((Join-Path $Dir 'settings.json'), ($settings | ConvertTo-Json -Compress -Depth 5), $utf8)
    $sound = 'Sounds\cf-installer-test.wav'
    [System.IO.File]::WriteAllBytes((Join-Path $Dir $sound), [byte[]](1..64))

    return @{ Secrets = $plain; MasterVolume = 37; Theme = 'light'; Sound = $sound }
}

# The text DPAPI (current user) opens from base64 `Data` (the app's secrets.json values), or $null when it cannot.
function Open-DpapiText([string] $Data) {
    if (-not ('System.Security.Cryptography.ProtectedData' -as [type])) { Add-Type -AssemblyName System.Security.Cryptography.ProtectedData }
    try {
        $bytes = [System.Security.Cryptography.ProtectedData]::Unprotect([Convert]::FromBase64String($Data), $null, [System.Security.Cryptography.DataProtectionScope]::CurrentUser)
        return [System.Text.Encoding]::UTF8.GetString($bytes)
    }
    catch { return $null }
}
