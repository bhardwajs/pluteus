param(
    [Parameter(Mandatory = $true)][string]$Sources,
    [Parameter(Mandatory = $true)][string]$NativeDir,
    [Parameter(Mandatory = $true)][string]$OutputFile
)

$ErrorActionPreference = 'Stop'
$nativeDll = (Resolve-Path -LiteralPath (Join-Path $NativeDir 'pluteus_c_v2.dll')).Path
$projectDir = Join-Path $env:BUCK_SCRATCH_PATH 'app'
$packageDir = [IO.Path]::GetFullPath((Join-Path $projectDir 'AppPackages'))
New-Item -ItemType Directory -Force -Path $projectDir | Out-Null
Copy-Item -Path (Join-Path $Sources 'app\*') -Destination $projectDir -Recurse

& dotnet.exe build (Join-Path $projectDir 'Pluteus.WinUI.csproj') -nologo -c Release `
    -p:Platform=x64 "-p:PluteusNativeDll=$nativeDll" "-p:AppxPackageDir=$packageDir/"
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }

$packages = @(Get-ChildItem -LiteralPath $packageDir -Filter '*.msix' -File -Recurse)
if ($packages.Count -ne 1) {
    throw "Expected one WinUI MSIX package, found $($packages.Count)."
}
Copy-Item -LiteralPath $packages[0].FullName -Destination $OutputFile
