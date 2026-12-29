param([string]$MSBuild = "msbuild")
$ErrorActionPreference = "Stop"
& $MSBuild "$PSScriptRoot\CoreTests.vcxproj" /m /p:Configuration=Debug /p:Platform=x64 /v:minimal /nologo
if ($LASTEXITCODE -ne 0) { throw "Test build failed" }
$testRunPath = Join-Path $PSScriptRoot (".runs\" + [Guid]::NewGuid().ToString("N"))
New-Item -ItemType Directory -Path $testRunPath | Out-Null
Copy-Item -LiteralPath "$PSScriptRoot\bin\CoreTests.exe" -Destination $testRunPath
& (Join-Path $testRunPath "CoreTests.exe")
if ($LASTEXITCODE -ne 0) { throw "Regression tests failed. Fixture directory: $testRunPath" }
Write-Host "Test fixtures: $testRunPath"
