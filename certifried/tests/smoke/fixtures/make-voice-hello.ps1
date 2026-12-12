# Makes voice-hello.wav, the smoke test's stand-in microphone (Task 2.9): Windows' own speech synthesizer (SAPI,
# System.Speech) saying "hello", as 16 kHz 16-bit mono PCM. The WAV is committed; run this only to make it again.
#   powershell -NoProfile -ExecutionPolicy Bypass -File certifried/tests/smoke/fixtures/make-voice-hello.ps1
$ErrorActionPreference = 'Stop'
Add-Type -AssemblyName System.Speech
$out = Join-Path $PSScriptRoot 'voice-hello.wav'
$format = New-Object System.Speech.AudioFormat.SpeechAudioFormatInfo(16000,
    [System.Speech.AudioFormat.AudioBitsPerSample]::Sixteen, [System.Speech.AudioFormat.AudioChannel]::Mono)
$synth = New-Object System.Speech.Synthesis.SpeechSynthesizer
try {
    $synth.SetOutputToWaveFile($out, $format)
    $synth.Speak('hello')
} finally {
    $synth.Dispose()
}
Write-Output ("wrote {0} ({1} bytes)" -f $out, (Get-Item $out).Length)
