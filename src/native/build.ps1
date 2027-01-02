param([switch]$Test)
$ErrorActionPreference = 'Stop'
Set-Location $PSScriptRoot
$tools = Join-Path $PSScriptRoot '..\..\.build'
$vc = "$tools\VC\Tools\MSVC\14.44.35207"
if (Test-Path $vc) {
    $sdk = "$tools\c\Include\10.0.26100.0"
    $env:INCLUDE = "$vc\include;$sdk\um;$sdk\shared;$sdk\ucrt;$sdk\winrt"
    $env:LIB = "$vc\lib\x64;$tools\c\um\x64;$tools\c\ucrt\x64"
    $env:Path = "$vc\bin\Hostx64\x64;$tools\c\bin\10.0.26100.0\x64;$tools\nsis-3.13\Bin;$env:Path"
}
$out = "..\..\publish\native"
$env:LINK = '/NODEFAULTLIB:libucrt.lib ucrt.lib'
New-Item -ItemType Directory -Force $out | Out-Null
$obj = Join-Path $tools 'native-obj'
New-Item -ItemType Directory -Force $obj | Out-Null
$noise = Get-ChildItem vendor\rnnoise\*.c
$objects = foreach ($source in $noise) {
    $file = Join-Path $obj ($source.BaseName + '.obj')
    if (!(Test-Path $file) -or (Get-ChildItem vendor\rnnoise | Where-Object LastWriteTime -gt (Get-Item $file).LastWriteTime)) {
        cl.exe /nologo /std:c11 /O2 /MT /c /W1 /FImalloc.h /D_USE_MATH_DEFINES /DNDEBUG /Fo"$file" $source.FullName | Out-Host
        if ($LASTEXITCODE) { exit 1 }
    }
    $file
}
$libs = @('user32.lib','ole32.lib','shell32.lib','advapi32.lib','gdi32.lib','comctl32.lib','uuid.lib','runtimeobject.lib','d3d11.lib','dxgi.lib','dxguid.lib','dwmapi.lib','ntdll.lib','coremessaging.lib','mfplat.lib','mfreadwrite.lib','mfuuid.lib','shlwapi.lib')
if ($Test) {
    cl.exe /nologo /utf-8 /std:c11 /experimental:c11atomics /O2 /W3 /MT /Fo"$obj\test.obj" /Fe"$obj\test.exe" test.c @objects /link /SUBSYSTEM:CONSOLE /OPT:REF @libs
    if ($LASTEXITCODE) { exit 1 }
    & "$obj\test.exe" "$obj"
    exit $LASTEXITCODE
}
rc.exe /nologo /fo "$obj\app.res" app.rc
if ($LASTEXITCODE) { exit 1 }
cl.exe /nologo /utf-8 /std:c11 /experimental:c11atomics /O1 /W3 /MT /DNDEBUG /Fo"$obj\app.obj" /Fe"$out\ReplayCapture.exe" app.c "$obj\app.res" @objects /link /SUBSYSTEM:WINDOWS /MANIFEST:NO /OPT:REF /OPT:ICF /INCREMENTAL:NO @libs
if ($LASTEXITCODE) { exit 1 }
makensis.exe /V2 /INPUTCHARSET UTF8 setup.nsi
exit $LASTEXITCODE
