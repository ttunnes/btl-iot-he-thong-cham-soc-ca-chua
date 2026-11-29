$ErrorActionPreference = "Stop"
$jar = Join-Path $PSScriptRoot "gradle-wrapper.jar"
$tempFile = Join-Path $PSScriptRoot ([guid]::NewGuid().ToString() + ".tmp")
try {
    Invoke-WebRequest -UseBasicParsing -TimeoutSec 25 -Uri "https://raw.githubusercontent.com/gradle/gradle/v8.9.0/gradle/wrapper/gradle-wrapper.jar" -OutFile $tempFile
    if ((Get-FileHash -Algorithm SHA256 -LiteralPath $tempFile).Hash -ne "498495120a03b9a6ab5d155f5de3c8f0d986a449153702fb80fc80e134484f17") {
        throw "Gradle wrapper checksum mismatch."
    }
    Move-Item -LiteralPath $tempFile -Destination $jar -Force
} finally {
    if (Test-Path -LiteralPath $tempFile) { Remove-Item -LiteralPath $tempFile }
}
