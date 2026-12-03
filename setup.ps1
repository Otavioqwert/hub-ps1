$ErrorActionPreference = 'Stop'
Set-Location $PSScriptRoot

function Run-Checked([string]$program, [string[]]$arguments) {
    & $program @arguments
    if ($LASTEXITCODE -ne 0) { throw "$program retornou codigo $LASTEXITCODE." }
}

function Find-VsWhere {
    $path = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio\Installer\vswhere.exe'
    if (Test-Path $path) { return $path }
    return $null
}

function Find-Vs {
    $vswhere = Find-VsWhere
    if (-not $vswhere) { return $null }
    return (& $vswhere -latest -products '*' -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath | Select-Object -First 1)
}

function Install-Winget([string]$id, [string[]]$extra = @()) {
    if (-not (Get-Command winget.exe -ErrorAction SilentlyContinue)) {
        throw "Instale o App Installer da Microsoft para usar o winget e execute setup.bat novamente."
    }
    Run-Checked 'winget.exe' (@('install', '--id', $id, '--exact', '--source', 'winget',
        '--accept-package-agreements', '--accept-source-agreements') + $extra)
}

try {
    if (-not [Environment]::Is64BitOperatingSystem) { throw 'A Hub requer Windows 64 bits.' }
    if ($env:PROCESSOR_ARCHITECTURE -notin @('AMD64', 'x86') -and
        $env:PROCESSOR_ARCHITEW6432 -ne 'AMD64') {
        throw 'Este setup requer Windows x64.'
    }

    if (-not (Get-Command py.exe -ErrorAction SilentlyContinue)) {
        Write-Host 'Instalando Python...'
        Install-Winget 'Python.Python.3.12'
    }
    $python = Join-Path $env:LOCALAPPDATA 'Programs\Python\Launcher\py.exe'
    if (-not (Test-Path $python)) {
        $launcher = Get-Command py.exe -ErrorAction SilentlyContinue
        if ($launcher) { $python = $launcher.Source }
    }
    if (-not (Test-Path $python)) {
        throw 'Python instalado, mas o inicializador py.exe nao foi encontrado. Reinicie o terminal e execute setup.bat novamente.'
    }
    & $python -3 -c 'import sys; sys.exit(sys.version_info < (3, 10))'
    if ($LASTEXITCODE -ne 0) { throw 'Instale Python 3.10 ou posterior e execute setup.bat novamente.' }

    $venv = Join-Path $PSScriptRoot '.tools'
    $toolPython = Join-Path $venv 'Scripts\python.exe'
    if (-not (Test-Path $toolPython)) { Run-Checked $python @('-3', '-m', 'venv', $venv) }
    Run-Checked $toolPython @('-m', 'pip', 'install', 'cmake>=3.21,<4', 'aqtinstall>=3.1,<4')
    $cmake = Join-Path $venv 'Scripts\cmake.exe'

    $vs = Find-Vs
    if (-not $vs) {
        Write-Host 'Instalando ferramentas C++ do Visual Studio. Isso pode demorar.'
        Install-Winget 'Microsoft.VisualStudio.2022.BuildTools' @(
            '--override', '--wait --passive --add Microsoft.VisualStudio.Workload.VCTools --includeRecommended'
        )
        $vs = Find-Vs
        if (-not $vs) {
            throw 'Ferramentas C++ nao encontradas. Conclua a instalacao do Visual Studio Build Tools e execute setup.bat novamente.'
        }
    }

    $qtRoot = Join-Path $PSScriptRoot '.qt'
    $qt = Join-Path $qtRoot '6.8.3\msvc2022_64'
    if (-not (Test-Path (Join-Path $qt 'lib\cmake\Qt6\Qt6Config.cmake'))) {
        Write-Host 'Baixando Qt 6.8.3...'
        Run-Checked $toolPython @('-m', 'aqt', 'install-qt', 'windows', 'desktop',
            '6.8.3', 'win64_msvc2022_64', '-O', $qtRoot, '--archives', 'qtbase')
    }

    $runtime = Join-Path $PSScriptRoot 'runtime'
    $duck = Join-Path $runtime 'duckstation'
    $existing = Get-ChildItem -LiteralPath $duck -Filter 'duckstation-qt-x64-ReleaseLTCG.exe' -Recurse -File -ErrorAction SilentlyContinue | Select-Object -First 1
    if (-not $existing) {
        Write-Host 'Baixando DuckStation oficial...'
        [Net.ServicePointManager]::SecurityProtocol = [Net.SecurityProtocolType]::Tls12
        $release = Invoke-RestMethod -Uri 'https://api.github.com/repos/stenzek/duckstation/releases/latest' -Headers @{ 'User-Agent' = 'Hub-PS1' }
        $asset = $release.assets | Where-Object { $_.name -eq 'duckstation-windows-x64-release.zip' } | Select-Object -First 1
        if (-not $asset -or $asset.digest -notmatch '^sha256:[a-f0-9]{64}$' -or
            $asset.browser_download_url -notlike 'https://github.com/stenzek/duckstation/releases/download/*') {
            throw 'A release oficial do DuckStation nao possui um arquivo x64 com SHA-256 verificavel.'
        }
        New-Item -ItemType Directory -Force -Path $runtime | Out-Null
        $archive = Join-Path $runtime 'duckstation-download.zip'
        $stage = Join-Path $runtime ('duckstation-extract-' + [guid]::NewGuid())
        try {
            Invoke-WebRequest -Uri $asset.browser_download_url -OutFile $archive -UseBasicParsing
            if ((Get-FileHash -LiteralPath $archive -Algorithm SHA256).Hash.ToLowerInvariant() -ne $asset.digest.Substring(7)) {
                throw 'O SHA-256 do DuckStation nao corresponde a release oficial.'
            }
            Expand-Archive -LiteralPath $archive -DestinationPath $stage
            $exe = Get-ChildItem -LiteralPath $stage -Filter 'duckstation-qt-x64-ReleaseLTCG.exe' -Recurse -File | Select-Object -First 1
            if (-not $exe) { throw 'Executavel do DuckStation nao encontrado no ZIP oficial.' }
            if (Test-Path $duck) { throw "A pasta $duck ja existe sem o executavel esperado. Renomeie-a antes de tentar novamente." }
            Move-Item -LiteralPath $stage -Destination $duck
        } finally {
            if (Test-Path $archive) { Remove-Item -LiteralPath $archive -Force }
            if (Test-Path $stage) { Remove-Item -LiteralPath $stage -Recurse -Force }
        }
    }

    Write-Host 'Compilando a Hub...'
    Run-Checked $cmake @('-S', $PSScriptRoot, '-B', (Join-Path $PSScriptRoot 'build-windows'),
        '-G', 'Visual Studio 17 2022', '-A', 'x64', "-DCMAKE_PREFIX_PATH=$qt")
    Run-Checked $cmake @('--build', (Join-Path $PSScriptRoot 'build-windows'), '--config', 'Release')
    $exe = Join-Path $PSScriptRoot 'build-windows\Release\hub-ps1.exe'
    if (-not (Test-Path $exe)) { throw 'Compilacao terminou sem gerar hub-ps1.exe.' }
    Run-Checked (Join-Path $qt 'bin\windeployqt.exe') @('--release', '--no-translations', $exe)
    Write-Host 'DuckStation requer uma BIOS importada de seu proprio console. Configure-a no primeiro uso.'
} catch {
    Write-Error $_
    exit 1
}
