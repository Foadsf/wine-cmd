@echo off
title compare test
echo %~nx0
set PROMPT=
path | find /c "PATH"
if /i "%OS%"=="Windows_NT" echo OS ok
set /a 1/0 2> nul || echo divide by zero fails
help > nul 2>&1
echo help errorlevel %errorlevel%
verify
vol > nul && echo vol ok
echo Y| choice /c YN > nul
echo choice gave %errorlevel%
set "P=C:\a\b\c.txt"
for %%p in ("%P%") do echo %%~dp %%~pp %%~np %%~xp