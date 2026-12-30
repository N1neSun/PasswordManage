param(
    [string]$MSBuild = "msbuild",
    [string]$Python = "python",
    [string]$OpenSSL = "C:\Program Files\Git\usr\bin\openssl.exe"
)
$ErrorActionPreference = 'Stop'
& $MSBuild "$PSScriptRoot\CoreTests.vcxproj" /m /p:Configuration=Debug /p:Platform=x64 /v:minimal /nologo
if ($LASTEXITCODE -ne 0) { throw 'Network test build failed' }
$testRoot = Join-Path $PSScriptRoot ('.runs\network-' + [Guid]::NewGuid().ToString('N'))
New-Item -ItemType Directory -Path $testRoot | Out-Null
Copy-Item -LiteralPath "$PSScriptRoot\bin\CoreTests.exe" -Destination $testRoot
$script:opensslStep = 0
function Invoke-FixtureOpenSSL([string[]]$Arguments) {
    $script:opensslStep++
    $quoted = ($Arguments | ForEach-Object { '"' + $_.Replace('"', '\"') + '"' }) -join ' '
    $helper = Start-Process -FilePath $OpenSSL -ArgumentList $quoted -WindowStyle Hidden -Wait -PassThru -RedirectStandardOutput (Join-Path $testRoot "openssl-$script:opensslStep.out") -RedirectStandardError (Join-Path $testRoot "openssl-$script:opensslStep.err")
    if ($helper.ExitCode -ne 0) { throw "Cannot generate HTTPS fixture credentials (step $script:opensslStep)." }
}
function Wait-FixtureReady($Process, [string]$File) {
    $deadline = [DateTime]::UtcNow.AddSeconds(15)
    while (-not (Test-Path -LiteralPath $File)) {
        if ($Process.HasExited -or [DateTime]::UtcNow -gt $deadline) { throw 'Network fixture did not start' }
        Start-Sleep -Milliseconds 100
    }
    return Get-Content -LiteralPath $File -Raw | ConvertFrom-Json
}
$server = $null; $crlServer = $null; $client = $null
$priorEnvironment = @{}
foreach ($variable in @('PWM_TEST_URL','PWM_TEST_CA','PWM_TEST_WRONG_CA','PWM_NETWORK_ONLY','NO_PROXY')) {
    $priorEnvironment[$variable] = [Environment]::GetEnvironmentVariable($variable, 'Process')
}
try {
    $ca = Join-Path $testRoot 'ca.pem'
    $key = Join-Path $testRoot 'server.key'
    $cert = Join-Path $testRoot 'server.pem'
    $wrongCa = Join-Path $testRoot 'wrong-ca.pem'
    Invoke-FixtureOpenSSL @('req','-x509','-newkey','rsa:2048','-nodes','-keyout',(Join-Path $testRoot 'ca.key'),'-out',$ca,'-days','2','-subj','/CN=PasswordManage Test CA')
    $crlReady = Join-Path $testRoot 'crl-ready.json'
    $crlArgs = @('-u', ('"' + "$PSScriptRoot\crl_fixture.py" + '"'), '--directory', ('"' + $testRoot + '"'), '--ready', ('"' + $crlReady + '"'))
    $crlServer = Start-Process -FilePath $Python -ArgumentList $crlArgs -WindowStyle Hidden -PassThru -RedirectStandardOutput (Join-Path $testRoot 'crl.out') -RedirectStandardError (Join-Path $testRoot 'crl.err')
    $crlUrl = (Wait-FixtureReady $crlServer $crlReady).crl_url
    $opensslRoot = $testRoot.Replace('\','/')
    @"
[ca]
default_ca = fixture
[fixture]
database = "$opensslRoot/index.txt"
serial = "$opensslRoot/serial"
new_certs_dir = "$opensslRoot"
certificate = "$opensslRoot/ca.pem"
private_key = "$opensslRoot/ca.key"
default_md = sha256
default_days = 2
default_crl_days = 1
policy = names
crl_extensions = crl_ext
[names]
commonName = supplied
[crl_ext]
authorityKeyIdentifier = keyid:always
"@ | Set-Content -LiteralPath (Join-Path $testRoot 'ca.cnf') -Encoding ASCII
    [IO.File]::WriteAllText((Join-Path $testRoot 'index.txt'),'')
    '1000' | Set-Content -LiteralPath (Join-Path $testRoot 'serial') -Encoding ASCII
    Invoke-FixtureOpenSSL @('ca','-config',(Join-Path $testRoot 'ca.cnf'),'-gencrl','-out',(Join-Path $testRoot 'crl.pem'))
    Invoke-FixtureOpenSSL @('crl','-in',(Join-Path $testRoot 'crl.pem'),'-outform','DER','-out',(Join-Path $testRoot 'fixture.crl'))
    Invoke-FixtureOpenSSL @('req','-newkey','rsa:2048','-nodes','-keyout',$key,'-out',(Join-Path $testRoot 'server.csr'),'-subj','/CN=localhost')
    @"
subjectAltName=DNS:localhost
basicConstraints=critical,CA:FALSE
keyUsage=critical,digitalSignature,keyEncipherment
extendedKeyUsage=serverAuth
subjectKeyIdentifier=hash
authorityKeyIdentifier=keyid,issuer
crlDistributionPoints=URI:$crlUrl
"@ | Set-Content -LiteralPath (Join-Path $testRoot 'extensions.cnf') -Encoding ASCII
    Invoke-FixtureOpenSSL @('x509','-req','-in',(Join-Path $testRoot 'server.csr'),'-CA',$ca,'-CAkey',(Join-Path $testRoot 'ca.key'),'-CAcreateserial','-out',$cert,'-days','2','-extfile',(Join-Path $testRoot 'extensions.cnf'))
    Invoke-FixtureOpenSSL @('req','-x509','-newkey','rsa:2048','-nodes','-keyout',(Join-Path $testRoot 'wrong-ca.key'),'-out',$wrongCa,'-days','2','-subj','/CN=Unrelated Test CA')
    $ready = Join-Path $testRoot 'ready.json'
    $arguments = @('-u', ('"' + "$PSScriptRoot\https_fixture.py" + '"'), '--cert', ('"' + $cert + '"'), '--key', ('"' + $key + '"'), '--ready', ('"' + $ready + '"'))
    $server = Start-Process -FilePath $Python -ArgumentList $arguments -WindowStyle Hidden -PassThru -RedirectStandardOutput (Join-Path $testRoot 'server.log') -RedirectStandardError (Join-Path $testRoot 'server-errors.log')
    $endpoint = (Wait-FixtureReady $server $ready).url
    $env:PWM_TEST_URL = $endpoint; $env:PWM_TEST_CA = $ca; $env:PWM_TEST_WRONG_CA = $wrongCa
    $env:PWM_NETWORK_ONLY = '1'; $env:NO_PROXY = 'localhost,127.0.0.1'
    $client = Start-Process -FilePath (Join-Path $testRoot 'CoreTests.exe') -WorkingDirectory $testRoot -WindowStyle Hidden -PassThru -RedirectStandardOutput (Join-Path $testRoot 'client.out') -RedirectStandardError (Join-Path $testRoot 'client.err')
    $null = $client.Handle
    $deadline = [DateTime]::UtcNow.AddMinutes(3)
    while (-not $client.WaitForExit(100)) {
        if ([DateTime]::UtcNow -gt $deadline) { throw 'HTTPS integration test timed out' }
    }
    $client.WaitForExit()
    $client.Refresh()
    Get-Content -LiteralPath (Join-Path $testRoot 'client.out')
    if ($client.ExitCode -ne 0) {
        Get-Content -LiteralPath (Join-Path $testRoot 'client.err')
        throw "HTTPS integration tests failed. Fixtures: $testRoot"
    }
    Write-Host "HTTPS/S3 fixtures: $testRoot"
} finally {
    foreach ($ownedProcess in @($client,$server,$crlServer)) {
        if ($ownedProcess -and -not $ownedProcess.HasExited) { Stop-Process -Id $ownedProcess.Id -Force }
    }
    foreach ($variable in $priorEnvironment.Keys) {
        [Environment]::SetEnvironmentVariable($variable, $priorEnvironment[$variable], 'Process')
    }
}
