<#
.SYNOPSIS
    Compila e executa o harness host (test/host/test_logic.cpp) em um executavel TEMPORARIO.

.DESCRIPTION
    O harness cobre a logica pura (headers de include/) e nao e uma suite Unity do PlatformIO
    (platformio.ini tem test_ignore = host). Este script substitui os dois blocos de comando que
    estavam no README e evita deixar .exe dentro do repositorio: o binario vai para %TEMP%.

    A ordem de busca do compilador e':
      1) -Cxx (caminho explicito);
      2) g++/clang++ no PATH (precisa de um SDK/libc do host - um clang sem Windows SDK/Mingw NAO serve);
      3) MinGW do PlatformIO (%USERPROFILE%\.platformio\packages\toolchain-gccmingw32\bin\g++.exe).
    Cada candidato passa por um teste de compilacao real (programa com <stdio.h>), porque "existe no
    PATH" nao garante que ele consiga incluir os cabecalhos da libc.

    O include do ArduinoJson e' procurado no diretorio de libdeps do PlatformIO. Sem ele o harness
    ainda compila, mas as suites de getUpdates/OTA que dependem de ArduinoJson ficam de fora
    (macros HAVE_*), e o script avisa.

.EXAMPLE
    .\tools\test_host.ps1
.EXAMPLE
    .\tools\test_host.ps1 -Cxx 'C:\msys64\mingw64\bin\g++.exe'
#>
[CmdletBinding()]
param(
    [string]$Cxx = '',
    [switch]$KeepExe
)

$ErrorActionPreference = 'Stop'

$root = Split-Path -Parent $PSScriptRoot
$testFile = Join-Path $root 'test\host\test_logic.cpp'
$includeDir = Join-Path $root 'include'
$exe = Join-Path $env:TEMP 'monidg_test_logic.exe'

if (-not (Test-Path -LiteralPath $testFile)) {
    throw "harness nao encontrado: $testFile"
}

function New-ProbeFile {
    $path = Join-Path $env:TEMP 'monidg_cxx_probe.cpp'
    $code = "#include <stdio.h>`nint main(void) { printf(`"ok`"); return 0; }`n"
    Set-Content -LiteralPath $path -Value $code -Encoding ASCII
    return $path
}

# Um compilador so' serve se conseguir compilar E ligar um programa trivial do host.
function Test-HostCompiler([string]$exePath) {
    if (-not $exePath -or -not (Test-Path -LiteralPath $exePath)) {
        return $false
    }

    $probeCpp = New-ProbeFile
    $probeExe = Join-Path $env:TEMP 'monidg_cxx_probe.exe'

    try {
        & $exePath $probeCpp -o $probeExe 2>&1 | Out-Null
        return ($LASTEXITCODE -eq 0 -and (Test-Path -LiteralPath $probeExe))
    } catch {
        return $false
    } finally {
        Remove-Item -LiteralPath $probeCpp, $probeExe -ErrorAction SilentlyContinue
    }
}

function Find-HostCompiler {
    if ($Cxx) {
        if (Test-HostCompiler $Cxx) { return $Cxx }
        throw "o compilador indicado em -Cxx nao compila um programa host: $Cxx"
    }

    foreach ($name in @('g++.exe', 'clang++.exe')) {
        $cmd = Get-Command $name -ErrorAction SilentlyContinue
        if ($cmd -and (Test-HostCompiler $cmd.Source)) {
            return $cmd.Source
        }
    }

    $mingw = Join-Path $env:USERPROFILE '.platformio\packages\toolchain-gccmingw32\bin\g++.exe'
    if (Test-HostCompiler $mingw) {
        return $mingw
    }

    return ''
}

function Find-ArduinoJson {
    $candidates = @()

    if ($env:PLATFORMIO_WORKSPACE_DIR) {
        $candidates += (Join-Path $env:PLATFORMIO_WORKSPACE_DIR 'libdeps\esp32dev\ArduinoJson\src')
    }

    $candidates += (Join-Path $root '.pio\libdeps\esp32dev\ArduinoJson\src')
    $candidates += (Join-Path $env:USERPROFILE '.platformio\libdeps\esp32dev\ArduinoJson\src')

    foreach ($candidate in $candidates) {
        if (Test-Path -LiteralPath (Join-Path $candidate 'ArduinoJson.h')) {
            return $candidate
        }
    }

    return ''
}

$compiler = Find-HostCompiler

if (-not $compiler) {
    throw @"
Nenhum compilador C++ de HOST utilizavel foi encontrado nesta maquina.

O harness precisa de uma libc do host: um 'clang++' sem Windows SDK/MSVC (ou sem MinGW) falha em
'stdio.h', e o toolchain do ESP32/ESP8266 gerado pelo PlatformIO nao produz executaveis do Windows.

Opcoes:
  - instale o MinGW/MSYS2 (g++) ou o Build Tools do Visual Studio (que habilita o clang++);
  - ou passe o caminho do compilador:  .\tools\test_host.ps1 -Cxx 'C:\caminho\g++.exe'
"@
}

$jsonDir = Find-ArduinoJson
$includeArgs = @('-I', $includeDir)

if ($jsonDir) {
    $includeArgs += @('-I', $jsonDir)
} else {
    Write-Warning 'ArduinoJson nao encontrado no PlatformIO; as suites que dependem dele (getUpdates/OTA) NAO serao compiladas.'
}

$built = $false

foreach ($std in @('c++17', 'c++1z')) {
    $compileArgs = @("-std=$std", '-Wall', '-Wextra') + $includeArgs + @($testFile, '-o', $exe)

    Write-Host "compilando com: $compiler (std=$std)"
    & $compiler @compileArgs

    if ($LASTEXITCODE -eq 0) {
        $built = $true
        break
    }

    Write-Warning "falhou com -std=$std; tentando o proximo padrao"
}

if (-not $built) {
    throw 'a compilacao do harness falhou (veja as mensagens acima)'
}

& $exe
$code = $LASTEXITCODE

if (-not $KeepExe) {
    Remove-Item -LiteralPath $exe -ErrorAction SilentlyContinue
}

exit $code
