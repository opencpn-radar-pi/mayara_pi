:: Install the dependencies for a 64-bit (msvc-64) build.
::
:: OpenCPN's 64-bit Windows build links the official wxWidgets 3.4.0
:: vc14x_x64 binaries, so the plugin must link the same ones. Everything else
:: the 32-bit win_deps.bat installs with choco (cmake, git, python, 7zip) is
:: already on the GitHub windows-2022 runner, except gettext, which comes as a
:: portable zip instead of the Poedit installer.
::
:: Output:
::     cache\wx-config.bat:
::          Script which sets wxWidgets_LIB_DIR and wxWidgets_ROOT_DIR
::     cache\gettext\bin:
::          msgfmt, msgmerge and xgettext; the caller puts this on PATH

@echo off
setlocal enabledelayedexpansion

set "CACHE_DIR=%~dp0..\cache"
if not exist "%CACHE_DIR%" mkdir "%CACHE_DIR%"

:: gettext, for the translations
set "GETTEXT_DIR=%CACHE_DIR%\gettext"
set "GETTEXT_URL=https://github.com/mlocati/gettext-iconv-windows/releases/download/v0.21-v1.16/gettext0.21-iconv1.16-static-64.zip"
if not exist "%GETTEXT_DIR%\bin\msgmerge.exe" (
  curl.exe -fsSL --retry 3 --retry-delay 2 -o "%CACHE_DIR%\gettext.zip" "%GETTEXT_URL%" || exit /b 1
  7z x -y "-o%GETTEXT_DIR%" "%CACHE_DIR%\gettext.zip" > nul || exit /b 1
)

:: wxWidgets 3.4.0, 64-bit
set "WX_DL=https://github.com/wxWidgets/wxWidgets/releases/download/v3.4.0"
set "WXWIN=%CACHE_DIR%\wxWidgets-3.4.0"
set "WX_LIB=%WXWIN%\lib\vc14x_x64_dll"
set "WX_MISSING="
for %%F in (include\wx\wx.h lib\vc14x_x64_dll\mswu\wx\setup.h lib\vc14x_x64_dll\wxmsw34u_core.lib) do (
  if not exist "%WXWIN%\%%F" set "WX_MISSING=1"
)
if defined WX_MISSING (
  for %%A in (wxMSW-3.4.0_vc14x_x64_Dev.7z wxWidgets-3.4.0-headers.7z) do (
    curl.exe -fsSL --retry 3 --retry-delay 2 -o "%CACHE_DIR%\%%A" "%WX_DL%/%%A" || exit /b 1
    7z x -y "-o%WXWIN%" "%CACHE_DIR%\%%A" > nul || exit /b 1
  )
)
for %%F in (include\wx\wx.h lib\vc14x_x64_dll\mswu\wx\setup.h lib\vc14x_x64_dll\wxmsw34u_core.lib) do (
  if not exist "%WXWIN%\%%F" (
    echo win_deps_x64: missing %WXWIN%\%%F
    exit /b 1
  )
)

echo set "wxWidgets_ROOT_DIR=%WXWIN%"> "%CACHE_DIR%\wx-config.bat"
echo set "wxWidgets_LIB_DIR=%WX_LIB%">> "%CACHE_DIR%\wx-config.bat"
type "%CACHE_DIR%\wx-config.bat"
exit /b 0
