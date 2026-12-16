# wake-to-open Task 8, corpus step 2 of 3: the voices. Reads <corpus>\tts-jobs.json (corpus-text.mjs) and speaks each
# job's SSML with its Windows SAPI voice (System.Speech) into <corpus>\<job.file>, 16 kHz mono 16-bit PCM. Offline: only
# the voices already installed on this PC; nothing is downloaded (ruling R14). A file that already exists is kept, so a
# second run only fills gaps.
#   pwsh -NoProfile -File certifried/wake/tests/corpus/corpus-tts.ps1 <corpus folder>
param([Parameter(Mandatory = $true)][string]$Corpus)
$ErrorActionPreference = 'Stop'
Add-Type -AssemblyName System.Speech
$root = (Resolve-Path $Corpus).Path
$jobs = Get-Content -Raw -LiteralPath (Join-Path $root 'tts-jobs.json') | ConvertFrom-Json
$fmt = New-Object System.Speech.AudioFormat.SpeechAudioFormatInfo(16000, [System.Speech.AudioFormat.AudioBitsPerSample]::Sixteen, [System.Speech.AudioFormat.AudioChannel]::Mono)
$synths = @{}
$made = 0; $kept = 0
foreach ($j in $jobs) {
  $out = Join-Path $root $j.file
  if (Test-Path -LiteralPath $out) { $kept++; continue }
  New-Item -ItemType Directory -Force -Path (Split-Path $out) | Out-Null
  if (-not $synths.ContainsKey($j.voice)) {
    $s = New-Object System.Speech.Synthesis.SpeechSynthesizer
    $s.SelectVoice($j.voice)
    $synths[$j.voice] = $s
  }
  $s = $synths[$j.voice]
  $tmp = "$out.part"
  $s.SetOutputToWaveFile($tmp, $fmt)
  $s.SpeakSsml($j.ssml)
  $s.SetOutputToNull()
  Move-Item -LiteralPath $tmp -Destination $out -Force
  $made++
  if ($made % 250 -eq 0) { "  $made made..." }
}
foreach ($s in $synths.Values) { $s.Dispose() }
"corpus-tts: $made made, $kept already there, $($jobs.Count) jobs"
