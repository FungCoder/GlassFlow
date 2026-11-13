param([switch]$SkipTests, [switch]$BuildOnly)
$ErrorActionPreference = 'Stop'
$projectRoot = Split-Path -Parent $PSScriptRoot
$vswherePath = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio\Installer\vswhere.exe'
if (-not (Test-Path -LiteralPath $vswherePath)) { throw '请先安装 Visual Studio C++ Build Tools 和 Windows SDK。' }
$installation = & $vswherePath -latest -products '*' -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
if (-not $installation) { throw '未找到 Visual Studio C++ 工具链。' }
$vcvars = Join-Path $installation 'VC\Auxiliary\Build\vcvarsall.bat'
$cmakeCommand = Get-Command cmake -ErrorAction SilentlyContinue
$cmakePath = if ($cmakeCommand) { $cmakeCommand.Source } else { Join-Path $installation 'Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\cmake.exe' }
$ctestPath = Join-Path (Split-Path -Parent $cmakePath) 'ctest.exe'
if (-not (Test-Path -LiteralPath $cmakePath)) { throw '未找到 CMake，请安装 Visual Studio CMake Tools。' }
$buildPath = Join-Path $projectRoot 'build'
New-Item -ItemType Directory -Path $buildPath -Force | Out-Null
$commands = @(
    '@echo off',
    'set VSLANG=1033',
    ('call "{0}" x86_amd64 >nul' -f $vcvars),
    'if errorlevel 1 exit /b 1',
    ('"{0}" -S "{1}" -B "{2}" -G "NMake Makefiles" -DCMAKE_BUILD_TYPE=Release -DBUILD_TESTING=ON' -f $cmakePath, $projectRoot, $buildPath),
    'if errorlevel 1 exit /b 1',
    ('"{0}" --build "{1}"' -f $cmakePath, $buildPath),
    'if errorlevel 1 exit /b 1'
)
if (-not $SkipTests) {
    $commands += ('"{0}" --test-dir "{1}" --output-on-failure' -f $ctestPath, $buildPath)
    $commands += 'if errorlevel 1 exit /b 1'
}
$batchPath = Join-Path $buildPath 'build-local.cmd'
[System.IO.File]::WriteAllLines($batchPath, $commands, [System.Text.Encoding]::Default)
& cmd.exe /d /c $batchPath
if ($LASTEXITCODE -ne 0) { throw "构建或测试失败，退出码 $LASTEXITCODE。" }
if ($BuildOnly) { return }
$releasePath = Join-Path $projectRoot 'dist\GlassFlow'
New-Item -ItemType Directory -Path $releasePath -Force | Out-Null
Copy-Item -LiteralPath (Join-Path $buildPath 'bin\GlassFlow.exe') -Destination $releasePath -Force
Write-Host "本地版本：$releasePath\GlassFlow.exe"
