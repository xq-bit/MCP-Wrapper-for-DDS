@echo off
rem Build and run the TaskManager unit test with the Visual Studio x64 environment.
call "C:\Program Files\Microsoft Visual Studio\2022\Community\VC\Auxiliary\Build\vcvars64.bat"
if errorlevel 1 exit /b 1
cd /d D:\ZRDDS\demos\MCPDemo
cl /nologo /EHsc /std:c++14 /utf-8 /I DDSService tests\task_manager_test.cpp DDSService\task_manager.cpp DDSService\service_utils.cpp /Fe:runtime_test\task_manager_test.exe
if errorlevel 1 exit /b 1
runtime_test\task_manager_test.exe
exit /b %errorlevel%
