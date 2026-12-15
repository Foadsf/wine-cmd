@echo off
set I=0
:loop
set /a I+=1
if %I% LSS 5 goto loop
echo I=%I%
goto :skip
echo never
:skip
call :fact 6
echo fact=%RESULT%
goto :eof
:fact
setlocal
set /a N=%1
if %N% LEQ 1 (endlocal & set RESULT=1 & goto :eof)
set /a M=N-1
call :fact %M%
set /a R=N*RESULT
endlocal & set RESULT=%R%
goto :eof