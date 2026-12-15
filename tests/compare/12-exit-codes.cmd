@echo off
rem Exit codes of "cmd /c" and EXIT, which batch callers depend on.
rem %COMSPEC% is the shell under test (compare-cmd.py sets it).
md exits
cd exits

> last-echo.cmd echo @cmd /c exit 1
>> last-echo.cmd echo @echo x
> last-rem.cmd echo @cmd /c exit 1
>> last-rem.cmd echo @rem x
> last-fail.cmd echo @cmd /c exit 1
> last-label.cmd echo @cmd /c exit 1
>> last-label.cmd echo :end
> last-if.cmd echo @cmd /c exit 1
>> last-if.cmd echo @if errorlevel 1 echo y
> missing-then-echo.cmd echo @idontexist 2^>nul
>> missing-then-echo.cmd echo @echo x
> missing-last.cmd echo @idontexist 2^>nul
> exitb-number.cmd echo @exit /b 5
> exitb-bare.cmd echo @cmd /c exit 2
>> exitb-bare.cmd echo @exit /b
> exit-bare.cmd echo @cmd /c exit 2
>> exit-bare.cmd echo @exit
> calls-bare.cmd echo @call exitb-bare.cmd
> setlocal-end.cmd echo @cmd /c exit 1
>> setlocal-end.cmd echo @setlocal
>> setlocal-end.cmd echo @endlocal

for %%f in (last-echo last-rem last-fail last-label last-if missing-then-echo missing-last exitb-number exitb-bare exit-bare calls-bare setlocal-end) do (
    "%COMSPEC%" /c %%f.cmd >nul
    call echo %%f: %%errorlevel%%
)

call exitb-bare.cmd
echo errorlevel after call of a bare exit /b: %errorlevel%
call exitb-bare.cmd && echo call succeeded || echo call failed

"%COMSPEC%" /c "cmd /c exit 1 & echo x" >nul
echo /c exit 1 then echo: %errorlevel%
"%COMSPEC%" /c "cmd /c exit 1 || echo x" >nul
echo /c exit 1 or echo: %errorlevel%
"%COMSPEC%" /c "cmd /c exit 1 && echo x" >nul
echo /c exit 1 and echo: %errorlevel%
"%COMSPEC%" /c "cmd /c exit 2 & exit /b" >nul
echo /c exit 2 then bare exit /b: %errorlevel%
"%COMSPEC%" /c "set /a 1/0" >nul 2>&1
echo /c set /a 1/0: %errorlevel%
"%COMSPEC%" /c "@ver >nul && echo ok"
cd ..
rd /s /q exits
