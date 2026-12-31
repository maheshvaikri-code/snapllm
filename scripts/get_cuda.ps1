# For users of the Windows download for NVIDIA GPUs: loads missing files of the CUDA Toolkit from NVIDIA,
# checks them, and puts them next to snapllm.exe. They have a licence of their own:
# https://docs.nvidia.com/cuda/eula/
#
#   powershell -ExecutionPolicy Bypass -File get_cuda.ps1 [-Yes]
param([string]$Folder = $PSScriptRoot, [switch]$Yes)
$ErrorActionPreference = "Stop"
$ProgressPreference = "SilentlyContinue"  # Showing the progress makes Windows PowerShell many times slower
$bin = Join-Path $Folder "bin"
if (-not (Test-Path -LiteralPath (Join-Path $bin "snapllm.exe"))) { throw "No SnapLLM in '$Folder'" }

$site = "https://developer.download.nvidia.com/compute/cuda/redist"
$packages = @(
  @{ Path = "cuda_cudart/windows-x86_64/cuda_cudart-windows-x86_64-12.6.77-archive.zip"
     Sum = "7a313bc0c93b1a50bb03aa9783a199ae70c3b66e2d8084da65e8254a8577b925"; Files = @("cudart64_12.dll") },
  @{ Path = "libcublas/windows-x86_64/libcublas-windows-x86_64-12.6.4.1-archive.zip"
     Sum = "1a87ec80f8c0e5a39badc87010d479930c5b63abd788b3a05bd688a5980a3d07"; Files = @("cublas64_12.dll", "cublasLt64_12.dll") })

function Test-Present([string]$Name) {
  foreach ($place in @($bin) + ($env:PATH -split ";")) {
    if ($place -and (Test-Path -LiteralPath ([IO.Path]::Combine($place.Trim('"'), $Name)))) { return $true }
  }
  return $false
}
$needed = @($packages | Where-Object { @($_.Files | Where-Object { -not (Test-Present $_) }).Count -gt 0 })
if ($needed.Count -eq 0) { exit 0 }

Write-Host "SnapLLM needs files of the CUDA Toolkit 12. They are not part of this download."
Write-Host "They can be loaded from NVIDIA now: up to 431 MB, and about 1 GB on the disk while unpacking."
Write-Host "By using them you accept the licence of NVIDIA: https://docs.nvidia.com/cuda/eula/"
if (-not $Yes) {
  if ((Read-Host "Load them now? [y/N]") -notmatch '^[yY]') { exit 1 }
}
[Net.ServicePointManager]::SecurityProtocol = [Net.ServicePointManager]::SecurityProtocol -bor [Net.SecurityProtocolType]::Tls12
Add-Type -AssemblyName System.IO.Compression.FileSystem
foreach ($package in $needed) {
  $zip = Join-Path $bin ("cuda-load-" + [guid]::NewGuid() + ".zip")
  try {
    Write-Host "Loading $($package.Path) ..."
    for ($try = 1; ; $try++) {  # Downloads can break off
      try {
        Invoke-WebRequest -UseBasicParsing -Uri "$site/$($package.Path)" -OutFile $zip
        if ((Get-FileHash -LiteralPath $zip -Algorithm SHA256).Hash -eq $package.Sum) { break }
        throw "The file from NVIDIA is not the expected one: $($package.Path)"
      } catch {
        if ($try -ge 4) { throw }
        Write-Host "$($_.Exception.Message) Trying again ..."
        Start-Sleep -Seconds (5 * $try)
      }
    }
    $archive = [IO.Compression.ZipFile]::OpenRead($zip)
    try {
      foreach ($entry in $archive.Entries) {
        $target = if ($entry.Name -eq "LICENSE") { "NVIDIA_LICENSE.txt" }
                  elseif ($package.Files -contains $entry.Name) { $entry.Name }
        if (-not $target) { continue }
        # Only a complete file gets its name. Otherwise a part of one would count as present after an interruption
        $part = Join-Path $bin "$target.part"
        [IO.Compression.ZipFileExtensions]::ExtractToFile($entry, $part, $true)
        Move-Item -LiteralPath $part -Destination (Join-Path $bin $target) -Force
      }
    } finally { $archive.Dispose() }
  } finally { Remove-Item -LiteralPath $zip -ErrorAction SilentlyContinue }
}
$still = @($packages.Files | Where-Object { -not (Test-Present $_) })
if ($still.Count -gt 0) { throw "Still missing: $($still -join ', ')" }
Write-Host "Done."
