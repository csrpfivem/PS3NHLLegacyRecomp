param([string]$Src, [string]$Zip, [string]$Root = "NHL Legacy Native")
Add-Type -AssemblyName System.IO.Compression
Add-Type -AssemblyName System.IO.Compression.FileSystem
if (Test-Path $Zip) { throw "refusing to overwrite $Zip" }
$srcFull = (Resolve-Path $Src).Path.TrimEnd('\')
$fs = [System.IO.File]::Open($Zip, [System.IO.FileMode]::CreateNew)
$za = New-Object System.IO.Compression.ZipArchive($fs, [System.IO.Compression.ZipArchiveMode]::Create)
$n = 0
Get-ChildItem $srcFull -Recurse -File | Sort-Object FullName | ForEach-Object {
    $rel = $_.FullName.Substring($srcFull.Length + 1).Replace('\', '/')
    $entry = "$Root/$rel"
    [System.IO.Compression.ZipFileExtensions]::CreateEntryFromFile($za, $_.FullName, $entry,
        [System.IO.Compression.CompressionLevel]::Optimal) | Out-Null
    $n++
}
$za.Dispose(); $fs.Dispose()
"entries: $n"
