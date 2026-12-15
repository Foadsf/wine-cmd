@echo off
mkdir one\two
pushd one\two
cd
for %%d in (.) do echo name %%~nxd
popd
cd one
cd ..
for %%d in (.) do if /i "%%~fd\"=="%~dp0" echo back at the start
cd /d %~dp0
cd one\two & cd ..\.. & echo back
rd /s /q one