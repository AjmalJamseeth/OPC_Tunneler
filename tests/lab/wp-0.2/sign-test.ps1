# Signs the WP-0.2 kit programs with a throw-away, self-signed TEST code-signing
# certificate (RSA 2048, SHA-256 file digest, no time stamp: no network use).
# The certificate and its private key are removed from the certificate store
# afterwards; only the public part (test-signing.cer) goes into the kit.
# This is NOT the product's signing (PLT-008 needs a purchased certificate,
# an owner decision); it only shows whether each Windows version can check a
# SHA-256 Authenticode signature.
param([Parameter(Mandatory = $true)][string]$Kit)
$ErrorActionPreference = 'Stop'

$signtool = Get-ChildItem "${env:ProgramFiles(x86)}\Windows Kits\10\bin\*\x64\signtool.exe" |
    Sort-Object FullName -Descending | Select-Object -First 1
if (-not $signtool) { throw 'signtool.exe not found (Windows SDK 10)' }

$cert = New-SelfSignedCertificate -Type CodeSigningCert `
    -Subject 'CN=SpanCOM OPC Tunneler TEST signing - not for release' `
    -KeyAlgorithm RSA -KeyLength 2048 -HashAlgorithm SHA256 `
    -CertStoreLocation Cert:\CurrentUser\My -NotAfter (Get-Date).AddYears(2)
try {
    $pfx = Join-Path $env:TEMP ("spancom-test-sign-" + [guid]::NewGuid() + '.pfx')
    $pwd = [guid]::NewGuid().ToString()
    $sec = ConvertTo-SecureString $pwd -AsPlainText -Force
    Export-PfxCertificate -Cert $cert -FilePath $pfx -Password $sec | Out-Null
    Export-Certificate -Cert $cert -FilePath (Join-Path $Kit 'test-signing.cer') | Out-Null
    foreach ($exe in Get-ChildItem $Kit -Recurse -Filter *.exe) {
        & $signtool.FullName sign /q /fd SHA256 /f $pfx /p $pwd $exe.FullName
        if ($LASTEXITCODE -ne 0) { throw "signtool failed on $($exe.FullName)" }
        Write-Host "signed (test certificate): $($exe.FullName)"
    }
} finally {
    if ($pfx -and (Test-Path $pfx)) { Remove-Item $pfx -Force }
    if ($cert) { Remove-Item -Path ("Cert:\CurrentUser\My\" + $cert.Thumbprint) -DeleteKey }
}
