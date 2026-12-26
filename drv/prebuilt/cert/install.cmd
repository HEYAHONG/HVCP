@echo off
setlocal EnableExtensions

rem Install the test-signed HVCP driver for the current Windows architecture.
rem Must be run from an elevated Administrator Command Prompt.
rem The public test certificate in this directory is imported into the local
rem machine Root and TrustedPublisher stores before devcon installs the package.

set "CERTS_DIR=%~dp0"
set "CERT_FILE=%CERTS_DIR%HVCPTestSign.cer"

whoami /groups | findstr /i /c:"S-1-16-12288" /c:"S-1-16-16384" >nul
if errorlevel 1 (
    echo ERROR: install.cmd must be run from an elevated Administrator Command Prompt.
    exit /b 2
)

if not exist "%CERT_FILE%" (
    echo ERROR: certificate not found: "%CERT_FILE%"
    exit /b 3
)

set "ARCH="
if /i "%PROCESSOR_ARCHITECTURE%"=="AMD64" set "ARCH=amd64"
if /i "%PROCESSOR_ARCHITEW6432%"=="AMD64" set "ARCH=amd64"
if not defined ARCH set "ARCH=i386"

set "TARGET=%CERTS_DIR%..\%ARCH%"
if not exist "%TARGET%\HVCPDriver.dll" (
    echo ERROR: signed driver DLL not found in "%TARGET%"
    exit /b 4
)
if not exist "%TARGET%\HVCPDriver.inf" (
    echo ERROR: driver INF not found in "%TARGET%"
    exit /b 4
)
if not exist "%TARGET%\WUDF.cat" (
    echo ERROR: signed driver catalog not found in "%TARGET%"
    exit /b 4
)

echo Importing HVCP test signing certificate...
certutil.exe -addstore -f Root "%CERT_FILE%"
if errorlevel 1 (
    echo ERROR: failed to add the test certificate to the trusted root store.
    exit /b 5
)
certutil.exe -addstore -f TrustedPublisher "%CERT_FILE%"
if errorlevel 1 (
    echo ERROR: failed to add the test certificate to the trusted publisher store.
    exit /b 5
)

echo Installing %ARCH% HVCPDriver package from "%TARGET%"...
pushd "%TARGET%"
"%TARGET%\devcon.exe" install "HVCPDriver.inf" "UMDF\HVCPDriver"
set "INSTALL_RC=%ERRORLEVEL%"
popd

if not "%INSTALL_RC%"=="0" (
    echo ERROR: devcon install failed with exit code %INSTALL_RC%.
    exit /b %INSTALL_RC%
)

echo HVCP driver installation completed for %ARCH%.
exit /b 0
