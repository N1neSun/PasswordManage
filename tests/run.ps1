param([string]$MSBuild = "msbuild")
$ErrorActionPreference = "Stop"
& $MSBuild "$PSScriptRoot\CoreTests.vcxproj" /m /p:Configuration=Debug /p:Platform=x64 /v:minimal /nologo
if ($LASTEXITCODE -ne 0) { throw "Test build failed" }
$initializationPath = Join-Path $PSScriptRoot (".runs\initialization-" + [Guid]::NewGuid().ToString("N"))
New-Item -ItemType Directory -Path $initializationPath | Out-Null
Copy-Item -LiteralPath "$PSScriptRoot\bin\CoreTests.exe" -Destination $initializationPath
$previousInitializationMode = $env:PWM_INITIALIZATION_ONLY
try {
    $env:PWM_INITIALIZATION_ONLY = '1'
    & (Join-Path $initializationPath "CoreTests.exe")
    if ($LASTEXITCODE -ne 0) { throw "Fresh initialization tests failed. Fixture directory: $initializationPath" }
} finally {
    $env:PWM_INITIALIZATION_ONLY = $previousInitializationMode
}
Write-Host "Initialization fixtures: $initializationPath"
$testRunPath = Join-Path $PSScriptRoot (".runs\" + [Guid]::NewGuid().ToString("N"))
New-Item -ItemType Directory -Path $testRunPath | Out-Null
Copy-Item -LiteralPath "$PSScriptRoot\bin\CoreTests.exe" -Destination $testRunPath
& (Join-Path $testRunPath "CoreTests.exe")
if ($LASTEXITCODE -ne 0) { throw "Regression tests failed. Fixture directory: $testRunPath" }
Write-Host "Test fixtures: $testRunPath"
