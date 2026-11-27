# Starts the Windows Mobile Hotspot on 2.4 GHz so the ESP32 (2.4 GHz only) has an
# uplink for the pass-through self test. Run with Windows PowerShell 5.1:
#   powershell.exe -ExecutionPolicy Bypass -File tools\hotspot.ps1 [ssid] [pass] [stop]
param(
  [string]$Ssid = "ESP32-LINK",
  [string]$Pass = "esp32link123",
  [switch]$Stop
)

Add-Type -AssemblyName System.Runtime.WindowsRuntime
$null = [Windows.Networking.NetworkOperators.NetworkOperatorTetheringManager, Windows.Networking.NetworkOperators, ContentType = WindowsRuntime]
$null = [Windows.Networking.Connectivity.NetworkInformation, Windows.Networking.Connectivity, ContentType = WindowsRuntime]

$asTaskOp = ([System.WindowsRuntimeSystemExtensions].GetMethods() | Where-Object {
    $_.Name -eq 'AsTask' -and $_.GetParameters().Count -eq 1 -and
    $_.GetParameters()[0].ParameterType.Name -eq 'IAsyncOperation`1'
  })[0]
$asTaskAction = ([System.WindowsRuntimeSystemExtensions].GetMethods() | Where-Object {
    $_.Name -eq 'AsTask' -and $_.GetParameters().Count -eq 1 -and
    $_.GetParameters()[0].ParameterType.Name -eq 'IAsyncAction'
  })[0]

function Await-Result($op, [Type]$type) {
  $task = $asTaskOp.MakeGenericMethod($type).Invoke($null, @($op))
  $task.Wait(30000) | Out-Null
  return $task.Result
}

$profile = [Windows.Networking.Connectivity.NetworkInformation]::GetInternetConnectionProfile()
if ($null -eq $profile) {
  Write-Output "no internet connection profile - connect the PC to WiFi first"
  exit 1
}
$mgr = [Windows.Networking.NetworkOperators.NetworkOperatorTetheringManager]::CreateFromConnectionProfile($profile)

if ($Stop) {
  $r = Await-Result ($mgr.StopTetheringAsync()) ([Windows.Networking.NetworkOperators.NetworkOperatorTetheringOperationResult])
  Write-Output "stop: $($r.Status)"
  exit 0
}

$conf = New-Object Windows.Networking.NetworkOperators.NetworkOperatorTetheringAccessPointConfiguration
$conf.Ssid = $Ssid
$conf.Passphrase = $Pass
$conf.Band = [Windows.Networking.NetworkOperators.TetheringWiFiBand]::TwoPointFourGigahertz
$r1 = Await-Result ($mgr.ConfigureAccessPointAsync($conf)) ([Windows.Networking.NetworkOperators.NetworkOperatorTetheringOperationResult])
Write-Output "configure: $($r1.Status) $($r1.AdditionalErrorMessage)"

$r2 = Await-Result ($mgr.StartTetheringAsync()) ([Windows.Networking.NetworkOperators.NetworkOperatorTetheringOperationResult])
Write-Output "start: $($r2.Status) $($r2.AdditionalErrorMessage)"
Write-Output "state: $($mgr.TetheringOperationalState) clients: $($mgr.ClientCount)"

Get-NetIPAddress -AddressFamily IPv4 |
  Where-Object { $_.IPAddress -like '192.168.137.*' } |
  ForEach-Object { Write-Output "gateway: $($_.IPAddress) ($($_.InterfaceAlias))" }
