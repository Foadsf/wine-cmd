@echo off
echo special ^& ^| ^< ^> ^^ chars
echo "quoted & not split"
echo percent %% sign
echo.
echo:colon
echo(paren
echo off on
echo    leading spaces
echo trailing spaces   
echo !bang! without delayed
set "X=a^b"
echo %X%
echo ^
continued
echo end