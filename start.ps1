$ErrorActionPreference = 'Stop'
Set-Location $PSScriptRoot
try {
    $exe = Join-Path $PSScriptRoot 'build-windows\Release\hub-ps1.exe'
    $worker = Join-Path $PSScriptRoot 'build-windows\Release\hub_service.py'
    if (-not (Test-Path $exe) -or -not (Test-Path $worker)) {
        throw 'Execute setup.bat primeiro para instalar e compilar a Hub.'
    }
    $env:HUB_PYTHON = Join-Path $PSScriptRoot '.tools\Scripts\python.exe'
    if (-not (Test-Path $env:HUB_PYTHON)) { throw 'Python da Hub ausente. Execute setup.bat novamente.' }
    $duck = Get-ChildItem -LiteralPath (Join-Path $PSScriptRoot 'runtime\duckstation') -Filter 'duckstation-qt-x64-ReleaseLTCG.exe' -Recurse -File -ErrorAction SilentlyContinue | Select-Object -First 1
    if ($duck) { $env:HUB_PLAYER = $duck.FullName }
    & $exe @args
    if ($LASTEXITCODE -ne 0) { throw "A Hub encerrou com codigo $LASTEXITCODE." }
} catch {
    Write-Error $_
    exit 1
}
