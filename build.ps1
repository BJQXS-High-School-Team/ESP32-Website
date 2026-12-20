param([ValidateSet('s3','c5','s3-ab')]$Chip='s3')
$ErrorActionPreference='Stop'
$ab=$Chip -eq 's3-ab'
if ($ab) { $Chip='s3' }
if (!$env:IDF_PATH) { . "$HOME/esp/esp-idf-v5.5/export.ps1" }
if ($Chip -eq 's3' -and !(Get-Command xtensa-esp32s3-elf-gcc -ErrorAction SilentlyContinue)) {
    $compiler=Get-Item "$HOME/.espressif/tools/xtensa-esp-elf/*/bin/xtensa-esp32s3-elf-gcc.exe" | Select-Object -Last 1
    $env:PATH="$($compiler.DirectoryName);$env:PATH"
}
Push-Location "$PSScriptRoot/firmware/$Chip"
$options=@("-DIDF_TARGET=esp32$Chip")
if ($ab) {
    $options+=@('-B','build-ab','-DSDKCONFIG=sdkconfig.ab','-DSDKCONFIG_DEFAULTS=sdkconfig.defaults;sdkconfig.ab.defaults')
}
python "$env:IDF_PATH/tools/idf.py" @options build
$rc=$LASTEXITCODE
if ($rc -eq 0) {
    $buildDir=if ($ab) { 'build-ab' } else { 'build' }
    python "$PSScriptRoot/tools/check_radio.py" $buildDir
    $rc=$LASTEXITCODE
}
Pop-Location
exit $rc
