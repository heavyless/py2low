$ErrorActionPreference = "Stop"
$root = Split-Path -Parent $MyInvocation.MyCommand.Path
Set-Location $root

$outDir = Join-Path $root "tests\out"
if (Test-Path $outDir) { Remove-Item -Recurse -Force $outDir }
New-Item -ItemType Directory -Path $outDir | Out-Null

$tests = Get-ChildItem (Join-Path $root "tests\*.py") | Sort-Object Name
$failed = 0

foreach ($t in $tests) {
    $name = $t.BaseName
    Write-Host "=== $name ==="

    $pyOut = (& python $t.FullName | Out-String).Replace("`r`n", "`n").TrimEnd()
    $cFile = "tests\out\$name.c"
    $cppFile = "tests\out\$name.cpp"
    $asmFile = "tests\out\$name.asm"
    $cExe = "tests\out\${name}_c.exe"
    $cppExe = "tests\out\${name}_cpp.exe"
    $asmObj = "tests\out\${name}_asm.obj"
    $asmExe = "tests\out\${name}_asm.exe"

    & ".\py2low.exe" "tests\$($t.Name)" -t all -o "tests\out"
    if ($LASTEXITCODE -ne 0) { Write-Host "FAIL transpile $name"; $failed++; continue }

    & gcc -O2 $cFile -o $cExe -lm
    if ($LASTEXITCODE -ne 0) { Write-Host "FAIL gcc $name"; $failed++; continue }
    $cOut = (& $cExe | Out-String).Replace("`r`n", "`n").TrimEnd()

    & g++ -std=c++17 -O2 $cppFile -o $cppExe
    if ($LASTEXITCODE -ne 0) { Write-Host "FAIL g++ $name"; $failed++; continue }
    $cppOut = (& $cppExe | Out-String).Replace("`r`n", "`n").TrimEnd()

    & nasm -f win64 $asmFile -o $asmObj
    if ($LASTEXITCODE -ne 0) { Write-Host "FAIL nasm $name"; $failed++; continue }
    & gcc $asmObj -o $asmExe -lm
    if ($LASTEXITCODE -ne 0) { Write-Host "FAIL link asm $name"; $failed++; continue }
    $asmOut = (& $asmExe | Out-String).Replace("`r`n", "`n").TrimEnd()

    $ok = $true
    if ($cOut -ne $pyOut) { Write-Host "  C mismatch:`n--- py ---`n$pyOut`n--- c ---`n$cOut"; $ok = $false }
    if ($cppOut -ne $pyOut) { Write-Host "  C++ mismatch:`n--- py ---`n$pyOut`n--- cpp ---`n$cppOut"; $ok = $false }
    if ($asmOut -ne $pyOut) { Write-Host "  ASM mismatch:`n--- py ---`n$pyOut`n--- asm ---`n$asmOut"; $ok = $false }

    if ($ok) { Write-Host "  PASS (C, C++, x86-64 ASM match Python)" } else { $failed++ }
}

if ($failed -gt 0) {
    Write-Host "`n$failed test(s) failed."
    exit 1
}
Write-Host "`nAll tests passed."
