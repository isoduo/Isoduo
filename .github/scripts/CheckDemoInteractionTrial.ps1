param(
    [Parameter(Mandatory)][string]$Report,
    [Parameter(Mandatory)][string]$Revision,
    [Parameter(Mandatory)][string]$RunId,
    [Parameter(Mandatory)][string]$Attempt,
    [Parameter(Mandatory)][int]$CTestExitCode
)

$ErrorActionPreference = 'Stop'
$build = Split-Path -Parent $Report
$routes = 'alt_f4', 'title_bar', 'system_close', 'field_pointer', 'field_keyboard', 'row_pointer', 'row_keyboard'
$expected = foreach ($appearance in 'web', 'material') {
    foreach ($route in $routes) { "demo_trial_${route}_$appearance" }
}

$errors = [Collections.Generic.List[string]]::new()
$results = @()
if ($CTestExitCode -ne 0) { $errors.Add("CTest exited $CTestExitCode") }
if ($Attempt -cne '1') { $errors.Add('Workflow reruns are not first attempts') }
$source = Get-Content (Join-Path $build 'source-revision.txt') -Raw
if ($source -cnotmatch ('^commit=' + [regex]::Escape($Revision) + '\r?\ndirty=(0|false|no)\r?\n$')) {
    $errors.Add('Build revision differs from workflow revision or was dirty')
}
if (Test-Path -LiteralPath $Report) {
    [xml]$xml = Get-Content -LiteralPath $Report -Raw
    $seen = [Collections.Generic.HashSet[string]]::new([StringComparer]::Ordinal)
    foreach ($case in $xml.SelectNodes('/testsuite/testcase')) {
        $name = $case.GetAttribute('name')
        if ($name -cnotin $expected -or !$seen.Add($name)) {
            $errors.Add("Unexpected or duplicate case $name")
        }
        $outcome = $case.GetAttribute('status')
        $duration = 0.0
        $validDuration = [double]::TryParse($case.GetAttribute('time'), [Globalization.NumberStyles]::AllowDecimalPoint,
            [Globalization.CultureInfo]::InvariantCulture, [ref]$duration)
        if (!$validDuration -or [double]::IsInfinity($duration)) { $errors.Add("Invalid duration for $name") }
        if ($outcome -cne 'run' -or $case.SelectSingleNode('failure|error|skipped')) {
            $errors.Add("Case did not pass: $name")
        } else {
            $outcome = 'passed'
        }
        $results += [ordered]@{ name = $name; outcome = $outcome; durationSeconds = $duration }
    }
    foreach ($name in $expected) {
        if (!$seen.Contains($name)) { $errors.Add("Missing case $name") }
    }
} else {
    $errors.Add('Missing CTest report')
}

[ordered]@{
    revision = $Revision
    preset = 'windows-clang-cl-release'
    runId = $RunId
    attempt = $Attempt
    ctestExitCode = $CTestExitCode
    results = $results
    errors = $errors
} | ConvertTo-Json -Depth 5 | Set-Content (Join-Path $build 'demo-interaction-evidence.json')
if ($errors.Count) { throw ($errors -join [Environment]::NewLine) }
