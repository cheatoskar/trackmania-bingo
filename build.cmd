@echo off
rem Builds bingo.dll (x86, MSVC Build Tools) and its tests, for all five games.
rem Output: build\ here, or the folder in BINGO_BUILD. Tests: scripts\test.ps1. Packages: scripts\package.ps1.
setlocal
set "VCVARS=C:\Program Files (x86)\Microsoft Visual Studio\18\BuildTools\VC\Auxiliary\Build\vcvarsamd64_x86.bat"
if not exist "%VCVARS%" (echo MSVC vcvarsamd64_x86.bat not found & exit /b 1)
call "%VCVARS%" >nul 2>nul || exit /b 1
cd /d "%~dp0"
set "B=%BINGO_BUILD%"
if "%B%"=="" set "B=build"
for %%d in ("%B%" "%B%\imgui" "%B%\obj" "%B%\test" "%B%\plugin" "%B%\modloader") do if not exist %%d mkdir %%d
rem the DLL names only its PDB file, not the build folder
set "LINK=/PDBALTPATH:%%_PDB%%"
set "HC=horizon-client"
set "TB=%HC%\plugins\tmx-browser"
set "CK=%HC%\plugins\client-common"
set "DEFS=/DNDEBUG /DUNICODE /D_UNICODE /DWIN32_LEAN_AND_MEAN /DNOMINMAX /D_CRT_SECURE_NO_WARNINGS"
set "INC=/I%HC%\include /I%HC%\src /I%HC%\ui-core\include /I%HC%\third_party\imgui /I%CK% /I%TB%\src /Isrc"
set "CXX=cl /nologo /c /O2 /MT /GS /Zi /W4 /WX /EHsc /std:c++17 /utf-8 %DEFS% %INC%"
set "CX3=cl /nologo /c /O2 /MT /GS /Zi /W3 /EHsc /std:c++17 /utf-8 %DEFS% %INC%"

if not exist "%B%\imgui_core.lib" (
  %CX3% /Fo"%B%\imgui\\" /Fd"%B%\imgui\i.pdb" %HC%\third_party\imgui\imgui.cpp %HC%\third_party\imgui\imgui_draw.cpp %HC%\third_party\imgui\imgui_tables.cpp %HC%\third_party\imgui\imgui_widgets.cpp || exit /b 1
  lib /nologo /OUT:"%B%\imgui_core.lib" "%B%\imgui\*.obj" || exit /b 1
)
if exist "%B%\obj\*.obj" del /q "%B%\obj\*.obj"
%CXX% /Fo"%B%\obj\\" /Fd"%B%\obj\p.pdb" src\bingo.cpp src\bingo_logic.cpp src\token_store.cpp src\earlier_runs.cpp %CK%\replayfile.cpp %TB%\src\tmx_logic.cpp %TB%\src\tmx_api.cpp %TB%\src\tmx_net.cpp || exit /b 1
rem stb_image is not mine: /W3
%CX3% /I%HC%\third_party\stb /Fo"%B%\obj\\" /Fd"%B%\obj\p.pdb" %TB%\src\thumb_decode.cpp || exit /b 1
link /nologo /DLL /DEBUG /OPT:REF /OPT:ICF /MACHINE:X86 /SAFESEH /DYNAMICBASE /NXCOMPAT /OUT:"%B%\plugin\bingo.dll" /PDB:"%B%\bingo.pdb" /IMPLIB:"%B%\bingo.lib" "%B%\obj\*.obj" "%B%\imgui_core.lib" user32.lib kernel32.lib shell32.lib winhttp.lib crypt32.lib || exit /b 1
copy /y plugin.json "%B%\plugin\plugin.json" >nul || exit /b 1
copy /y icon.png "%B%\plugin\icon.png" >nul || exit /b 1
rem the mod for the ModLoader: hands the plugin to the Horizon Client
%CXX% /Fo"%B%\modloader\\" /Fd"%B%\modloader\m.pdb" src\modloader\bingo_mod.cpp || exit /b 1
link /nologo /DLL /DEBUG /OPT:REF /OPT:ICF /MACHINE:X86 /SAFESEH /DYNAMICBASE /NXCOMPAT /OUT:"%B%\modloader\BingoMod.dll" /PDB:"%B%\modloader\BingoMod.pdb" /IMPLIB:"%B%\modloader\BingoMod.lib" "%B%\modloader\bingo_mod.obj" kernel32.lib || exit /b 1

%CXX% /I%CK%\tests /I%TB%\tests /Fo"%B%\test\\" /Fd"%B%\test\t.pdb" %CK%\tests\client_host.cpp tests\bingo_test.cpp tests\bingo_fakehost.cpp || exit /b 1
set "LOGIC="%B%\obj\bingo_logic.obj" "%B%\obj\earlier_runs.obj" "%B%\obj\replayfile.obj" "%B%\obj\tmx_logic.obj" "%B%\obj\tmx_api.obj" "%B%\obj\thumb_decode.obj""
link /nologo /DEBUG /MACHINE:X86 /OUT:"%B%\bingo_test.exe" "%B%\test\bingo_test.obj" %LOGIC% user32.lib kernel32.lib || exit /b 1
link /nologo /DEBUG /MACHINE:X86 /OUT:"%B%\bingo_fakehost.exe" "%B%\test\bingo_fakehost.obj" "%B%\test\client_host.obj" %LOGIC% "%B%\imgui_core.lib" user32.lib kernel32.lib shell32.lib gdi32.lib || exit /b 1
echo built %B%\plugin\bingo.dll
