param(
    [string]$CCompiler = '',
    [string]$Python = 'python'
)
$ErrorActionPreference = 'Stop'
$firmwareRoot = [System.IO.Path]::GetFullPath((Join-Path $PSScriptRoot '..'))
$testOutput = Join-Path $firmwareRoot 'build-tests'
New-Item -ItemType Directory -Path $testOutput -Force | Out-Null
if ([string]::IsNullOrWhiteSpace($CCompiler)) {
    foreach ($name in @('gcc', 'clang', 'tcc')) {
        $candidate = Get-Command $name -ErrorAction SilentlyContinue
        if ($candidate) { $CCompiler = $candidate.Source; break }
    }
}
if ([string]::IsNullOrWhiteSpace($CCompiler)) {
    throw '호스트 C 컴파일러가 필요합니다. -CCompiler에 gcc, clang 또는 tcc 실행 파일 전체 경로를 지정하세요. ARM 크로스 컴파일러는 사용할 수 없습니다.'
}
function Invoke-CTest([string]$Name, [string[]]$Sources, [string[]]$Definitions = @()) {
    $outputFile = Join-Path $testOutput "$Name.exe"
    $compilerArgs = @('-std=c11', '-Wall', '-Werror', "-I$firmwareRoot/include")
    $compilerArgs += $Definitions
    $compilerArgs += $Sources | ForEach-Object { Join-Path $firmwareRoot $_ }
    $compilerArgs += @('-o', $outputFile)
    & $CCompiler @compilerArgs
    if ($LASTEXITCODE -ne 0) { throw "$Name 컴파일 실패" }
    & $outputFile
    if ($LASTEXITCODE -ne 0) { throw "$Name 시험 실패" }
}
Invoke-CTest 'test_protocol' @('src/ppg_protocol.c', 'tests/test_protocol.c')
Invoke-CTest 'test_app' @('src/ppg_protocol.c', 'src/ppg_app.c', 'tests/test_app.c')
Invoke-CTest 'test_sensor_default' @('src/maxm86161.c', 'tests/test_sensor.c')
# 아래 활성값은 모의 레지스터 시험 전용이며 MCU 빌드에 전달하지 않는다.
Invoke-CTest 'test_sensor_mock_qualified' @('src/maxm86161.c', 'tests/test_sensor.c') @(
    '-DMAXM86161_QUALIFIED_PROFILE_MASK=7', '-DMAXM86161_LED_CODE_LIMIT=10'
)
& $Python -X utf8 -m unittest discover -s (Join-Path $firmwareRoot 'tests') -p test_link.py -v
if ($LASTEXITCODE -ne 0) { throw 'PC 도구 시험 실패' }
Write-Output '모든 호스트 모의시험을 통과했습니다. 실물 보드 검증 결과는 포함하지 않습니다.'
