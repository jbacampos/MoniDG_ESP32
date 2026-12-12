#requires -Version 5.1
<#
   Extrai as metricas de um ensaio prolongado (captura da serial) para fechar a Etapa 13.

   Uso:
     .\tools\analisa_ensaio.cmd                                   # usa %TEMP%\soak_e13.txt
     .\tools\analisa_ensaio.cmd -Log "$env:TEMP\cap_outro.txt"

   Use o wrapper .cmd: ele chama o PowerShell com -ExecutionPolicy Bypass apenas para ESTE processo e
   funciona no Windows PowerShell 5.1 (o .ps1 direto esbarra na ExecutionPolicy).

   Sai com codigo 1 se o log nao existir. Nao abre a porta serial: so le o arquivo.
#>
param(
   [string]$Log = (Join-Path $env:TEMP 'soak_e13.txt')
)

if (-not (Test-Path -LiteralPath $Log)) {
   Write-Host "log nao encontrado: $Log" -ForegroundColor Red
   exit 1
}

$linhas = Get-Content -LiteralPath $Log

function Contar([string]$padrao) {
   return ($linhas | Select-String -Pattern $padrao).Count
}

function Maior([string]$padrao, [string]$grupo = '1') {
   $valores = $linhas |
      Select-String -Pattern $padrao |
      ForEach-Object { [int64]$_.Matches[0].Groups[$grupo].Value }

   if (-not $valores) { return 0 }

   return ($valores | Measure-Object -Maximum).Maximum
}

function Menor([string]$padrao, [string]$grupo = '1') {
   $valores = $linhas |
      Select-String -Pattern $padrao |
      ForEach-Object { [int64]$_.Matches[0].Groups[$grupo].Value }

   if (-not $valores) { return 0 }

   return ($valores | Measure-Object -Minimum).Minimum
}

# Uptime (ms) da primeira e da ultima linha com carimbo "[123]".
$carimbos = $linhas | Select-String -Pattern '^\[(\d+)\]' | ForEach-Object { [int64]$_.Matches[0].Groups[1].Value }
$primeiro = if ($carimbos) { ($carimbos | Measure-Object -Minimum).Minimum } else { 0 }
$ultimo = if ($carimbos) { ($carimbos | Measure-Object -Maximum).Maximum } else { 0 }
$horas = if ($ultimo -gt $primeiro) { [math]::Round(($ultimo - $primeiro) / 3600000.0, 2) } else { 0 }

# Reinicios: banner impresso no boot (` MoniDG_ESP32`, sem sufixo desde que o FIRMWARE_STAGE saiu).
# A primeira ocorrencia costuma ser a da propria gravacao.
$banners = ($linhas | Select-String -Pattern '^\s*MoniDG_ESP32\s*$').Count

# Menor heap livre visto: "minfree=NNNNN" (bytes) e "min NNNNk" (kB do banner).
$heapMinBytes = Menor 'minfree=(\d+)'
$heapMinBannerK = Menor '\|\s*min\s+(\d+)k'
$heapMin = if ($heapMinBytes -gt 0) { $heapMinBytes } elseif ($heapMinBannerK -gt 0) { $heapMinBannerK * 1024 } else { 0 }

$relatorio = [ordered]@{
   'log'                            = $Log
   'linhas'                         = $linhas.Count
   'duracao observada (h)'          = $horas
   'banners de boot no log'         = $banners
   'amostragem atrasada (avisos)'   = Contar 'amostragem atrasada'
   'maior intervalo do loop (ms)'   = Maior 'maior intervalo entre amostras = (\d+)ms'
   'fila com gaps (!=0)'            = ($linhas | Select-String -Pattern 'gaps=[1-9]').Count
   'erros de VFS/FS'                = Contar '\[E\]\[vfs\]|VFS erro|erro de FS'
   'MQTT conectado'                 = Contar 'TB: mqtt conectado'
   'MQTT falhas/reconexoes'         = Contar 'TB:.*(falh|reconect|sem conexao|timeout)'
   'Telegram getUpdates ok=1'       = Contar 'getUpdates fim ok=1'
   'Telegram getUpdates ok=0'       = Contar 'getUpdates fim ok=0'
   'heap minimo visto (bytes)'      = $heapMin
   'watchdog/panic'                 = Contar 'Guru Meditation|abort\(\)|rst:0x|Task watchdog'
}

Write-Host ''
Write-Host '=== Metricas do ensaio (Etapa 13) ===' -ForegroundColor Cyan

foreach ($chave in $relatorio.Keys) {
   Write-Host ('{0,-32} {1}' -f $chave, $relatorio[$chave])
}

Write-Host ''

if ($relatorio['banners de boot no log'] -gt 0) {
   Write-Host 'ATENCAO: houve boot durante o ensaio. Confira se foi planejado (a primeira linha do log' -ForegroundColor Yellow
   Write-Host 'e a da gravacao; qualquer banner depois disso e um reinicio nao planejado).' -ForegroundColor Yellow
}

if ($relatorio['watchdog/panic'] -gt 0) {
   Write-Host 'ATENCAO: ha indicios de reset por watchdog/panic no log.' -ForegroundColor Red
}
