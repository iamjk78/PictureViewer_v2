# ctest na Windows výstup Qt testů nezachytí — spustit je napřímo a vypsat, co selhalo.
$env:QT_QPA_PLATFORM = "offscreen"
foreach ($exe in (Get-ChildItem build -Recurse -Filter "*_tests.exe")) {
  Write-Host "=== $($exe.Name)"
  $report = "$($exe.BaseName).txt"
  & $exe.FullName -o "$report,txt" | Out-Null
  Write-Host "exit code: $LASTEXITCODE"
  if (Test-Path $report) {
    $lines = Get-Content $report
    $show = $false
    foreach ($l in $lines) {
      if ($l -match "^FAIL") { $show = $true } elseif ($l -match "^(PASS|Totals|QWARN)") { $show = $false }
      if ($show -or $l -match "^Totals") { $l }
    }
  }
}
