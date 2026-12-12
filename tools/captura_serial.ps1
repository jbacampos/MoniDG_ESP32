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

   O log e' gravado em LOTE (a cada 4 KiB ou 200 ms) e decodificado como UTF-8: gravar uma linha por
   vez (AutoFlush) fazia o driver da serial perder linhas nas rajadas de ~12 linhas de cada requisicao
   do Telegram, e o encoding ASCII trocava os acentos por '?'. Se a porta desaparecer no meio (cabo
   removido), o laco espera 200 ms por iteracao em vez de girar em falso; reabrir a porta apos um
   replug ainda exige uma nova captura.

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
   # Buffer de leitura grande e UTF-8 ANTES de abrir:
   #  - ReadBufferSize 16 KiB: cada requisicao do Telegram imprime ~12 linhas de uma vez; com o buffer
   #    padrao (4 KiB) e o disco sendo escrito, o driver estourava e PERDIA LINHAS no log;
   #  - Encoding UTF-8: o ESP32 imprime acentos em UTF-8 ("Energizacao", "Duracao"); o default ASCII
   #    trocava cada byte >= 0x80 por '?' no arquivo.
   $sp.ReadBufferSize = 16384
   $sp.Encoding = New-Object System.Text.UTF8Encoding($false)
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

# Gravacao em LOTE (sem AutoFlush por linha): cada linha escrita em disco no meio de uma rajada de
# serial fazia o driver estourar e perder linhas. O buffer vai para o arquivo a cada 4 KiB ou 200 ms,
# o que mantem o log "quase ao vivo" para o `analisa_ensaio.cmd` sem apertar o driver.
$sw = New-Object System.IO.StreamWriter($Out, $true, (New-Object System.Text.UTF8Encoding($false)))
$sw.AutoFlush = $false

$pendente = New-Object System.Text.StringBuilder
$ultimoFlush = Get-Date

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
      $chunk = ''

      try {
         # ReadExisting entrega o que chegou, sem esperar o fim de uma linha: e' o que evita perder
         # bytes quando a placa imprime um bloco inteiro de uma vez.
         $chunk = $sp.ReadExisting()
      } catch {
         # Porta removida (cabo/placa). Sem dado a ler, nao gira em falso.
         Start-Sleep -Milliseconds 200
         continue
      }

      if ($chunk.Length -eq 0) {
         Start-Sleep -Milliseconds 20
      } else {
         $null = $pendente.Append($chunk)
      }

      if ($pendente.Length -ge 4096 -or (((Get-Date) - $ultimoFlush).TotalMilliseconds -ge 200)) {
         if ($pendente.Length -gt 0) {
            $sw.Write($pendente.ToString())
            $pendente.Clear()
         }

         $sw.Flush()
         $ultimoFlush = Get-Date
      }
   }
} finally {
   # Sempre fecha o que estiver pendente e marca o fim, mesmo se a porta morrer no meio.
   try {
      if ($pendente.Length -gt 0) {
         $sw.Write($pendente.ToString())
         $pendente.Clear()
      }

      $sw.WriteLine("# fim $(Get-Date -Format s)")
      $sw.Close()
   } catch {
      Write-Host "AVISO: falha ao gravar o log: $($_.Exception.Message)" -ForegroundColor Yellow
   }

   try {
      $sp.Close()
   } catch {
      # Dispositivo removido: nada a fechar.
   }

   Set-Content -LiteralPath $done -Value (Get-Date -Format s) -Encoding utf8
   Write-Host "captura gravada em $Out ($((Get-Content -LiteralPath $Out).Count) linhas)"
}
