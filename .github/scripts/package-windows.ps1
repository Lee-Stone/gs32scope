#requires -Version 7.0
param(
    [Parameter(Mandatory)] [string]$BuildDirectory,
    [Parameter(Mandatory)] [string]$OutputDirectory,
    [Parameter(Mandatory)] [ValidatePattern('^V(0|[1-9][0-9]*)\.(0|[1-9][0-9]*)\.(0|[1-9][0-9]*)\z', Options = 'None')]
    [string]$Version
)

$ErrorActionPreference = 'Stop'
$build = (Resolve-Path -LiteralPath $BuildDirectory).Path
$repo = (Resolve-Path -LiteralPath (Join-Path $PSScriptRoot '../..')).Path
$executable = "GS32Scope $Version.exe"
$manualSource = Join-Path $repo 'README.pdf'
$manualName = 'GS32Scope用户手册.pdf'
$pdf = [System.IO.File]::OpenRead($manualSource)
try {
    $header = [byte[]]::new(5)
    if ($pdf.Read($header, 0, $header.Length) -ne 5 -or
        [System.Text.Encoding]::ASCII.GetString($header) -ne '%PDF-') {
        throw 'README.pdf is not a PDF file'
    }
}
finally {
    $pdf.Dispose()
}

$runtimeDlls = @('libgcc_s_seh-1.dll', 'libstdc++-6.dll', 'libwinpthread-1.dll')
$requiredFiles = @($executable, 'glfw3.dll', 'libspdlog.dll', 'gdb.exe', 'imgui.ini', 'drivers/gs32link_gslink.dll')
$requiredFiles += $runtimeDlls
$requiredFiles += $runtimeDlls | ForEach-Object { "drivers/$_" }
$requiredFiles += @(
    'drivers/GS32Scope/GS32Scope.c',
    'drivers/GS32Scope/GS32Scope.h',
    'drivers/GS32Scope/GS32ScopeRecorder.c',
    'drivers/GS32Scope/GS32ScopeRecorder.h',
    'fonts/fontawesome/fa-solid-900.ttf',
    'fonts/fontawesome/LICENSE.txt',
    'fonts/inter/Inter_18pt-Regular.ttf',
    'fonts/inter/Inter_28pt-Bold.ttf',
    'fonts/inter/LICENSE.txt',
    'fonts/noto/NotoSansCJKsc-Medium.otf',
    'fonts/noto/NotoSansCJKsc-Bold.otf',
    'fonts/noto/LICENSE.txt'
)

foreach ($relativePath in $requiredFiles) {
    $file = Get-Item -LiteralPath (Join-Path $build $relativePath)
    if ($file.PSIsContainer -or $file.Length -eq 0) {
        throw "Invalid build output: $relativePath"
    }
}

$package = (New-Item -ItemType Directory -Path $OutputDirectory -Force).FullName
if (Get-ChildItem -LiteralPath $package -Force | Select-Object -First 1) {
    throw "Package directory must be empty: $package"
}

foreach ($relativePath in $requiredFiles) {
    $destination = Join-Path $package $relativePath
    New-Item -ItemType Directory -Path (Split-Path -Parent $destination) -Force | Out-Null
    Copy-Item -LiteralPath (Join-Path $build $relativePath) -Destination $destination
}
Copy-Item -LiteralPath (Join-Path $repo 'LICENSE'), (Join-Path $repo 'README.md') -Destination $package
Copy-Item -LiteralPath (Join-Path $repo 'images') -Destination $package -Recurse
Copy-Item -LiteralPath $manualSource -Destination (Join-Path $package $manualName)

# Exercise the packaged executables without compiler directories on PATH.
function Assert-ExecutableOutput([string]$FileName, [string]$Argument, [string]$ExpectedText) {
    $start = [System.Diagnostics.ProcessStartInfo]::new()
    $start.FileName = Join-Path $package $FileName
    $start.ArgumentList.Add($Argument)
    $start.WorkingDirectory = $package
    $start.Environment['PATH'] = "$env:SystemRoot\System32;$env:SystemRoot"
    $start.UseShellExecute = $false
    $start.RedirectStandardOutput = $true
    $start.RedirectStandardError = $true
    $child = [System.Diagnostics.Process]::Start($start)
    try {
        $stdout = $child.StandardOutput.ReadToEndAsync()
        $stderr = $child.StandardError.ReadToEndAsync()
        if (!$child.WaitForExit(30000)) {
            $child.Kill()
            throw "$FileName $Argument timed out"
        }
        $output = $stdout.GetAwaiter().GetResult() + $stderr.GetAwaiter().GetResult()
        if ($child.ExitCode -ne 0 -or !$output.Contains($ExpectedText)) {
            throw "$FileName $Argument failed (exit $($child.ExitCode))`n$output"
        }
        Write-Output "Passed: $FileName $Argument"
    }
    finally {
        $child.Dispose()
    }
}

Assert-ExecutableOutput $executable '--help' '--project'
Assert-ExecutableOutput 'gdb.exe' '--version' 'GNU gdb'

$searchPath = [System.Runtime.InteropServices.DllImportSearchPath]::UseDllDirectoryForDependencies -bor
    [System.Runtime.InteropServices.DllImportSearchPath]::System32
$driver = [System.Runtime.InteropServices.NativeLibrary]::Load(
    (Join-Path $package 'drivers/gs32link_gslink.dll'), [object].Assembly, $searchPath
)
try {
    foreach ($symbol in 'gs32_get_version', 'gs32_list_jtag_devices', 'gs32_open', 'gs32_read') {
        [void][System.Runtime.InteropServices.NativeLibrary]::GetExport($driver, $symbol)
    }
    Write-Output 'Passed: packaged JTAG driver loads and exports the expected API'
}
finally {
    [System.Runtime.InteropServices.NativeLibrary]::Free($driver)
}
