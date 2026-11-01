param(
    [string]$BuildDirectory = '',
    [ValidateRange(0, 7)][int]$QualifiedProfileMask = 0,
    [ValidateRange(0, 255)][int]$LedCodeLimit = 0
)
$ErrorActionPreference = 'Stop'
$firmwareRoot = [System.IO.Path]::GetFullPath((Join-Path $PSScriptRoot '..'))
if ([string]::IsNullOrWhiteSpace($BuildDirectory)) {
    $BuildDirectory = Join-Path $firmwareRoot 'build'
}
$configureArgs = @('-S', $firmwareRoot, '-B', $BuildDirectory, '-G', 'Ninja', '-DCMAKE_BUILD_TYPE=MinSizeRel',
    "-DPPG_QUALIFIED_PROFILE_MASK=$QualifiedProfileMask", "-DPPG_LED_CODE_LIMIT=$LedCodeLimit")
if (-not (Test-Path -LiteralPath (Join-Path $BuildDirectory 'CMakeCache.txt'))) {
    $configureArgs += "-DCMAKE_TOOLCHAIN_FILE=$firmwareRoot/cmake/arm-none-eabi.cmake"
}
& cmake @configureArgs
if ($LASTEXITCODE -ne 0) { throw 'CMake 구성 실패' }
& cmake --build $BuildDirectory
if ($LASTEXITCODE -ne 0) { throw '펌웨어 빌드 실패' }
