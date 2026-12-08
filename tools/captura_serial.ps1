#requires -Version 7
<#
   Captura a serial da placa por um periodo, sem reinicia-la (ou com -Reset, reiniciando de proposito).

   Exemplos:
     .\tools\captura_serial.ps1 -Seconds 600
     .\tools\captura_serial.ps1 -Seconds 300 -Out "$env:TEMP\cap_queda_energia.txt"
     .\tools\captura_serial.ps1 -Seconds 60 -Reset      # reinicia a placa e captura o boot

   Observacao: a porta serial e' exclusiva. Feche o monitor do PlatformIO (ou qualquer outro programa
   usando a COM) antes de rodar, e nao rode duas capturas ao mesmo tempo.
#>
param(
   [string]$Port = 'COM3',
   [int]$Seconds = 600,
   [string]$Out = (Join-Path $env:TEMP 'captura_serial.txt'),
   [switch]$Reset
)

$done = [System.IO.Path]::ChangeExtension($Out, '.done')
Remove-Item -LiteralPath $done -Force -ErrorAction SilentlyContinue

Set-Content -LiteralPath $Out -Value "# inicio $(Get-Date -Format s) porta=$Port duracao=${Seconds}s reset=$Reset" -Encoding utf8

try {
   $sp = New-Object System.IO.Ports.SerialPort -ArgumentList $Port, 115200, 'None', 8, 'One'
   $sp.ReadTimeout = 5000
   $sp.Open()
} catch {
   Write-Host "ERRO: nao foi possivel abrir $Port - $($_.Exception.Message)" -ForegroundColor Red
   Write-Host "Feche o monitor da PlatformIO (ou outro programa) e tente de novo." -ForegroundColor Yellow
   exit 1
}

$sw = New-Object System.IO.StreamWriter($Out, $true, [System.Text.UTF8Encoding]::new($false))
$sw.AutoFlush = $true

try {
   if ($Reset) {
      # Pulso em EN (RTS) com DTR liberado: equivale a apertar o EN da placa.
      $sp.DtrEnable = $false
      $sp.RtsEnable = $true
      Start-Sleep -Milliseconds 200
      $sp.RtsEnable = $false
   }

   $deadline = (Get-Date).AddSeconds($Seconds)

   while ((Get-Date) -lt $deadline) {
      try {
         $line = $sp.ReadLine()
      } catch {
         continue
      }

      if ($line -ne $null) {
         $sw.WriteLine($line)
      }
   }
} finally {
   $sw.WriteLine("# fim $(Get-Date -Format s)")
   $sw.Close()
   $sp.Close()
   Set-Content -LiteralPath $done -Value (Get-Date -Format s) -Encoding utf8
   Write-Host "captura gravada em $Out ($((Get-Content -LiteralPath $Out).Count) linhas)"
}
