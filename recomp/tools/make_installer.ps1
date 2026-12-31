# Builds dist\Cristalis-Setup.exe from the built game (build\, see build.ps1), after the installer of
# Kahna (Bahamut Lagoon Recomp), and the same files as a portable zip beside it.
#
# The installer holds the program, the FFmpeg DLLs and the read-me files. It never holds the game's
# data, saves or settings: those come from the player's own copy when it is installed. The program
# itself contains the game's code translated to C++, so the installer stays for personal use.
#
# Since 1.11.4 the files and Uninstall.exe are resources of the installer (setup.c), the import of the
# decompression is a plain one, and both programs say who made them (version information, manifest):
# the installer of 1.11.2 and 1.11.3 (files appended to the program, the decompression looked up by
# name, Uninstall.exe made by cutting the installer short and changing its icon) was flagged by four
# antivirus engines that score by such signs (VirusTotal, RecompStore's check). Above all its files are
# now stored as they are, not compressed (128 MB instead of 50): a big block of compressed data in an
# unsigned program is what those engines took for hidden malware. Measured on VirusTotal, 2026-12-02:
# the new layout compressed 5/68, stripped (-s, no symbols after the sections) 3/67, stored 1/67
# (Bkav alone, which flags nearly anything). -Compress makes the smaller one again.
param([string]$Output = (Join-Path (Split-Path (Split-Path $PSScriptRoot)) 'dist'), [switch]$Compress)
$ErrorActionPreference = 'Stop'
$recomp = Split-Path $PSScriptRoot -Parent
$build = Join-Path (Split-Path $recomp) 'build'
$ffmpeg = Join-Path (Split-Path $recomp) 'tools\ffmpeg\ffmpeg-n8.1-latest-win64-lgpl-shared-8.1'
$setupDir = Join-Path $PSScriptRoot 'setup'
New-Item -ItemType Directory -Force $Output | Out-Null
$version = [regex]::Match((Get-Content (Join-Path (Split-Path $recomp) 'project.h') -Raw), '#define GAME_VERSION "([^"]+)"').Groups[1].Value
$numbers = @(($version -split '\.') + @('0', '0', '0', '0'))[0..3] -join ','

# name inside the installation folder -> source file
$files = [ordered]@{
    'crystal_defenders.exe' = Join-Path $build 'crystal_defenders.exe'
    'avcodec-62.dll' = Join-Path $build 'avcodec-62.dll'
    'avutil-60.dll' = Join-Path $build 'avutil-60.dll'
    'swresample-6.dll' = Join-Path $build 'swresample-6.dll'
    'FFmpeg-LICENSE.txt' = Join-Path $ffmpeg 'LICENSE.txt'
    'LICENSE.txt' = Join-Path (Split-Path (Split-Path $PSScriptRoot)) 'LICENSE' # this project's (MIT)
    'DarkLauncher-LICENSE.txt' = Join-Path (Split-Path (Split-Path $PSScriptRoot)) 'kit\launcher\LICENSE' # DarkLauncher's (MIT)
    'LISEZMOI.txt' = Join-Path $setupDir 'LISEZMOI.txt'
    'README.txt' = Join-Path $setupDir 'README.txt'
}

# A program's resources: its icon, who made it and what it is (version information), its manifest, and
# for the installer the files and the uninstaller (RCDATA 100 and 101, read by setup.c)
function Build-Program([string]$exe, [string]$icon, [string]$description, [string]$name, [string[]]$data) {
    $rc = Join-Path $Output "$name.rc"
    $res = Join-Path $Output "$name.res.o"
    $lines = @(
        "1 ICON `"$icon`"",
        "1 24 `"setup.manifest`"",
        "1 VERSIONINFO",
        "FILEVERSION $numbers",
        "PRODUCTVERSION $numbers",
        "FILEOS 0x40004",
        "FILETYPE 0x1",
        "BEGIN",
        "  BLOCK `"StringFileInfo`"",
        "  BEGIN",
        "    BLOCK `"040904B0`"",
        "    BEGIN",
        "      VALUE `"CompanyName`", `"Darkwoods (github.com/Claudio5702)`"",
        "      VALUE `"FileDescription`", `"$description`"",
        "      VALUE `"FileVersion`", `"$version`"",
        "      VALUE `"InternalName`", `"$name`"",
        "      VALUE `"LegalCopyright`", `"MIT License, github.com/Claudio5702/Cristalis`"",
        "      VALUE `"OriginalFilename`", `"$name.exe`"",
        "      VALUE `"ProductName`", `"Cristalis`"",
        "      VALUE `"ProductVersion`", `"$version`"",
        "    END",
        "  END",
        "  BLOCK `"VarFileInfo`"",
        "  BEGIN",
        "    VALUE `"Translation`", 0x409, 1200",
        "  END",
        "END"
    )
    for ($k = 0; $k -lt $data.Count; $k++) { $lines += "$(100 + $k) RCDATA `"$($data[$k] -replace '\\', '/')`"" }
    [IO.File]::WriteAllLines($rc, $lines)
    & windres $rc -O coff -o $res --include-dir (Join-Path $recomp 'resources') --include-dir $setupDir
    if ($LASTEXITCODE -ne 0) { throw "resource build failed: $name" }
    # -mwindows: no console window; the program attaches to a terminal itself when started from one
    & clang -std=c11 -O2 -Wall (Join-Path $setupDir 'setup.c') $res -o $exe -mwindows -static -lole32 -luuid -lshell32 -luser32 -lgdi32 -ladvapi32 -lcabinet -s
    if ($LASTEXITCODE -ne 0) { throw "build failed: $name" }
    [IO.File]::Delete($rc)
    [IO.File]::Delete($res)
}

# The uninstaller: the same program without files, with the grey icon
$uninstall = Join-Path $Output 'Uninstall.exe'
Build-Program $uninstall 'crystal_defenders_uninstall.ico' 'Cristalis uninstaller' 'Uninstall' @()

# Files are compressed with the Windows Compression API (LZMS); setup.c undoes it with the same API.
Add-Type @'
using System; using System.Runtime.InteropServices;
public static class CdPack {
  [DllImport("cabinet.dll", SetLastError = true)] static extern bool CreateCompressor(uint algorithm, IntPtr routines, out IntPtr handle);
  [DllImport("cabinet.dll", SetLastError = true)] static extern bool Compress(IntPtr handle, byte[] data, UIntPtr size, byte[] buffer, UIntPtr bufferSize, out UIntPtr used);
  [DllImport("cabinet.dll")] static extern bool CloseCompressor(IntPtr handle);
  public static byte[] Pack(byte[] data) {
    IntPtr h;
    if (!CreateCompressor(5, IntPtr.Zero, out h)) return null;
    byte[] buffer = new byte[data.Length + 65536];
    UIntPtr used;
    bool ok = Compress(h, data, (UIntPtr)data.Length, buffer, (UIntPtr)buffer.Length, out used);
    CloseCompressor(h);
    if (!ok || (ulong)used >= (ulong)data.Length) return null;
    Array.Resize(ref buffer, (int)used);
    return buffer;
  }
}
'@

# The payload: [file data ...][table][u64 table offset][u32 count]["CDSETUP1"], offsets from its start
$payload = Join-Path $Output 'payload.bin'
$fs = [IO.File]::Open($payload, 'Create', 'Write')
try {
    $bw = New-Object IO.BinaryWriter($fs)
    $table = New-Object IO.MemoryStream
    $tw = New-Object IO.BinaryWriter($table)
    $count = 0
    foreach ($name in $files.Keys) {
        $src = $files[$name]
        if (-not (Test-Path -LiteralPath $src)) { throw "missing: $src" }
        $data = [IO.File]::ReadAllBytes($src)
        $offset = $fs.Position
        $packed = $null                   # stored as it is (unless -Compress, and then only when smaller)
        if ($Compress) { $packed = [CdPack]::Pack($data) }
        if ($packed) { $bw.Write($packed) } else { $bw.Write($data) }
        $nb = New-Object byte[] 260
        $enc = [Text.Encoding]::ASCII.GetBytes($name)
        [Array]::Copy($enc, $nb, $enc.Length)
        $tw.Write($nb)
        $tw.Write([uint32]0)          # struct padding before the 64-bit fields
        $tw.Write([uint64]$data.Length)
        $tw.Write([uint64]$offset)
        $count++
    }
    $tableOffset = $fs.Position
    $bw.Write($table.ToArray())
    $bw.Write([uint64]$tableOffset)
    $bw.Write([uint32]$count)
    $bw.Write([Text.Encoding]::ASCII.GetBytes('CDSETUP1'))
    $bw.Flush()
} finally { $fs.Close() }

$out = Join-Path $Output 'Cristalis-Setup.exe'
Build-Program $out 'crystal_defenders.ico' 'Cristalis setup' 'Cristalis-Setup' @($payload, $uninstall)
[IO.File]::Delete($payload)
[IO.File]::Delete($uninstall)
'{0}  ({1:N0} octets, {2} fichiers)' -f $out, (Get-Item -LiteralPath $out).Length, $count

# The same files as a portable zip, the program at its top, beside the installer: for RecompLauncher,
# which installs and updates games as plain folders (Claudio5702/Cristalis#2), and for anyone who
# prefers no installer. No settings file in it (an update would replace the player's): the program
# writes its own on the first start, and asks for the player's copy of the game then. With
# recomplauncher.json, which tells RecompLauncher how to set the game up and start it.
$zip = Join-Path $Output "Cristalis-v$version-Windows-x64.zip"
Get-ChildItem -LiteralPath $Output -Filter 'Cristalis-v*-Windows-x64.zip' | Remove-Item
Add-Type -AssemblyName System.IO.Compression, System.IO.Compression.FileSystem
$archive = [IO.Compression.ZipFile]::Open($zip, [IO.Compression.ZipArchiveMode]::Create)
try {
    foreach ($name in $files.Keys) {
        [void][IO.Compression.ZipFileExtensions]::CreateEntryFromFile($archive, $files[$name], $name, [IO.Compression.CompressionLevel]::Optimal)
    }
    [void][IO.Compression.ZipFileExtensions]::CreateEntryFromFile($archive, (Join-Path (Split-Path $recomp) 'recomplauncher.json'), 'recomplauncher.json')
} finally { $archive.Dispose() }
'{0}  ({1:N0} octets, {2} fichiers)' -f $zip, (Get-Item -LiteralPath $zip).Length, ($files.Count + 1)
