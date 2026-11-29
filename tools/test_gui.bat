@echo off
rem Run the full pytest suite on Windows, including the tests that open windows.
rem Usage (venv activated, from the repository root):  tools\test_gui.bat [pytest options]
setlocal
set PYVKGAME_GUI_TESTS=1
if "%PYTHON%"=="" set PYTHON=python
"%PYTHON%" -m pytest %*
exit /b %ERRORLEVEL%
