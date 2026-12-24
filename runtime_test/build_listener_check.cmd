@echo off
rem Build the native integration check in runtime_test; no DDSService process is started.
call "C:\Program Files\Microsoft Visual Studio\2022\Community\VC\Auxiliary\Build\vcvars64.bat"
if errorlevel 1 exit /b 1
cd /d D:\ZRDDS\demos\MCPDemo\runtime_test
cl /nologo /EHsc /MDd /std:c++14 /utf-8 /wd4828 /D_ZRDDSCPPINTERFACE /I..\DDSService /ID:\ZRDDS\ZRDDS-2.5.0\include\CPlusPlusInterface /ID:\ZRDDS\ZRDDS-2.5.0\include\ZRDDSCoreInterface /Felistener_discovery_native.exe ..\tests\listener_discovery_native.cpp ..\DDSService\DDSService\x64\Debug\dds_service_coordinator.obj ..\DDSService\DDSService\x64\Debug\dds_service_registry.obj ..\DDSService\DDSService\x64\Debug\domain_participant_manager.obj ..\DDSService\DDSService\x64\Debug\publication_manager.obj ..\DDSService\DDSService\x64\Debug\qos_config.obj ..\DDSService\DDSService\x64\Debug\subscription_manager.obj ..\DDSService\DDSService\x64\Debug\topic_manager.obj ..\DDSService\DDSService\x64\Debug\type_adapter_manager.obj ..\DDSService\DDSService\x64\Debug\task_manager.obj ..\DDSService\DDSService\x64\Debug\service_cleanup.obj ..\DDSService\DDSService\x64\Debug\service_utils.obj ..\DDSService\DDSService\x64\Debug\dds_event_manager.obj /link /LIBPATH:D:\ZRDDS\ZRDDS-2.5.0\lib ZRDDSCppzd_VS2015.lib Advapi32.lib Ws2_32.lib
exit /b %errorlevel%
