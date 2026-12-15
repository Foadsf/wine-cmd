@echo off
set A=1
call :sub 2 "two words" three
echo back A=%A% R=%R%
setlocal
set A=local
echo inside %A%
endlocal & set R=returned
echo outside %A% R=%R%
call :ret
echo errorlevel after ret=%errorlevel%
goto :eof

:sub
echo args: [%1] [%~2] [%3] [%4] count
echo all: %*
shift
echo after shift: %1 %2
set R=fromsub
goto :eof

:ret
exit /b 7