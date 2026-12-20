. "$HOME/esp/esp-idf-v5.5/export.ps1" *> $null
$compiler=Get-Item "$HOME/.espressif/tools/xtensa-esp-elf/*/bin/xtensa-esp32s3-elf-gcc.exe" | Select-Object -Last 1
$env:PATH="$($compiler.DirectoryName);$env:PATH"
ninja -C firmware/s3/build -k 0 *> errors.log
Get-Content errors.log | Select-String 'error:|undefined reference|overflowed|CMake Error' | ForEach-Object {($_.Line -replace '.*refactor/','').Substring(0,[math]::Min(180,($_.Line -replace '.*refactor/','').length))} | Sort-Object -Unique | Select-Object -First 60
