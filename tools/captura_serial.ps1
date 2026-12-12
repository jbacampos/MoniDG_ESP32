#requires -Version 5.1
<#
   Captura a serial da placa por um periodo, sem reinicia-la (ou com -Reset, reiniciando de proposito).

   Exemplos:
     .\tools\captura_serial.cmd -Seconds 600
     .\tools\captura_serial.cmd -Seconds 300 -Out "$env:TEMP\cap_queda_energia.txt"
     .\tools\captura_serial.cmd -Seconds 60 -Reset      # reinicia a placa e captura o boot

   Use o wrapper .cmd: ele chama o PowerShell com -ExecutionPolicy Bypass apenas para ESTE processo
   (a politica da maquina nao e' alterada) e funciona no Windows PowerShell 5.1, sem exigir o PS7.
   Chamar o .ps1 direto pelo '.\tools\captura_serial.ps1' esbarra na ExecutionPolicy (Restricted).

   A porta e' DETECTADA automaticamente quando ha' uma unica serial (a CH340 desta bancada ja'
   apareceu como COM3 e como COM8 dependendo da porta USB). Com mais de uma, use -Port COMx.

   Observacao: a porta serial e' exclusiva. Feche o monitor do PlatformIO (ou qualquer outro programa
   usando a COM) antes de rodar, e nao rode duas capturas ao mesmo tempo.
#>
param(
   [string]$Port = '',
   [int]$Seconds = 600,
   [string]$Out = (Join-Path $env:TEMP 'captura_serial.txt'),
   [switch]$Reset
)

if ([string]::IsNullOrWhiteSpace($Port)) {
   $disponiveis = [System.IO.Ports.SerialPort]::GetPortNames()

   if ($disponiveis.Count -eq 1) {
      $Port = $disponiveis[0]
      Write-Host "porta: $Port (unica serial encontrada)"
   } elseif ($disponiveis.Count -eq 0) {
      Write-Host "ERRO: nenhuma porta serial encontrada. Conecte a placa e tente de novo." -ForegroundColor Red
      exit 1
   } else {
      Write-Host ("ERRO: mais de uma porta serial (" + ($disponiveis -join ', ') + "). Use -Port COMx.") -ForegroundColor Red
      exit 1
   }
}

$done = [System.IO.Path]::ChangeExtension($Out, '.done')
Remove-Item -LiteralPath $done -Force -ErrorAction SilentlyContinue

Set-Content -LiteralPath $Out -Value "# inicio $(Get-Date -Format s) porta=$Port duracao=${Seconds}s reset=$Reset" -Encoding utf8

try {
   $sp = New-Object System.IO.Ports.SerialPort -ArgumentList $Port, 115200, 'None', 8, 'One'
   $sp.ReadTimeout = 5000
   $sp.Open()
} catch {
   Write-Host "ERRO: nao foi possivel abrir $Port - $($_.Exception.Message)" -ForegroundColor Red

   $disponiveis = [System.IO.Ports.SerialPort]::GetPortNames()

   if ($disponiveis.Count -gt 0) {
      Write-Host ("Portas seriais disponiveis: " + ($disponiveis -join ', ')) -ForegroundColor Yellow
   } else {
      Write-Host "Nenhuma porta serial disponivel (placa desconectada?)." -ForegroundColor Yellow
   }

   Write-Host "Feche o monitor da PlatformIO (ou outro programa) e tente de novo; use -Port COMx se a placa estiver em outra porta." -ForegroundColor Yellow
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
