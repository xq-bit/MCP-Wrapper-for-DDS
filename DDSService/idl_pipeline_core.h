// IDL 构建流水线 idl_pipeline_core.h
/*
  职责：
  - 限制 IDL 请求大小并调用 IdlAdapter Schema Parser；
  - 管理 work/<struct 类型名> 确定性产物目录；
  - 同步运行 zrddsgen 和 Visual C++ 编译器；
  - 写入原始 IDL、Adapter ABI、Adapter 实现、构建日志和 manifest；
  - 返回可由 MCP 直接解析的一行 JSON 构建结果。

  IDL 语法解析和 Adapter C++ 生成分别位于：
  - idl_adapter_schema.h/.cpp
  - adapter_code_generator.h/.cpp
*/
#pragma once

#include <windows.h>

#include "adapter_code_generator.h"
#include "idl_adapter_schema.h"
#include "service_utils.h"

#include <functional>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

namespace IdlPipeline
{

static const std::size_t MAX_IDL_SIZE = 128 * 1024;

// 部署路径不再编译进程序。显式环境变量优先；未设置时按标准仓库布局推导：
// <workspace>/DDSMCP/DDSService/x64/<Configuration>/DDSService.exe
// <workspace>/ZRDDS-2.5.0
inline std::string environment_path(const wchar_t* name)
{
    const DWORD size = GetEnvironmentVariableW(name, NULL, 0);
    if (size == 0)
        return std::string();
    std::vector<wchar_t> buffer(static_cast<std::size_t>(size));
    const DWORD length = GetEnvironmentVariableW(name, buffer.data(), size);
    if (length == 0 || length >= size)
        return std::string();
    std::string result = ServiceUtils::wide_to_utf8(std::wstring(buffer.data(), length));
    while (result.size() > 3 && (result.back() == '\\' || result.back() == '/'))
        result.pop_back();
    return result;
}

inline std::string absolute_path(const std::string& path)
{
    const std::wstring wide = ServiceUtils::utf8_to_wide(path);
    if (wide.empty())
        return std::string();
    const DWORD size = GetFullPathNameW(wide.c_str(), 0, NULL, NULL);
    if (size == 0)
        return std::string();
    std::vector<wchar_t> buffer(static_cast<std::size_t>(size));
    const DWORD length = GetFullPathNameW(wide.c_str(), size, buffer.data(), NULL);
    if (length == 0 || length >= size)
        return std::string();
    return ServiceUtils::wide_to_utf8(std::wstring(buffer.data(), length));
}

inline std::string parent_directory(std::string path)
{
    while (!path.empty() && (path.back() == '\\' || path.back() == '/'))
        path.pop_back();
    const std::size_t separator = path.find_last_of("\\/");
    return separator == std::string::npos ? std::string() : path.substr(0, separator);
}

inline std::string executable_directory()
{
    std::vector<wchar_t> buffer(32768, L'\0');
    const DWORD length = GetModuleFileNameW(NULL, buffer.data(), static_cast<DWORD>(buffer.size()));
    if (length == 0 || length >= buffer.size())
        return std::string();
    return parent_directory(
        ServiceUtils::wide_to_utf8(std::wstring(buffer.data(), length)));
}

inline const std::string& service_root()
{
    static const std::string value = []()
    {
        const std::string configured = environment_path(L"DDSMCP_SERVICE_ROOT");
        if (!configured.empty())
            return absolute_path(configured);

        std::string root = executable_directory();
        for (int level = 0; level < 3 && !root.empty(); ++level)
            root = parent_directory(root);
        return absolute_path(root);
    }();
    return value;
}

inline const std::string& zrdds_home()
{
    static const std::string value = []()
    {
        const std::string configured = environment_path(L"ZRDDS_HOME");
        if (!configured.empty())
            return absolute_path(configured);
        return absolute_path(parent_directory(service_root()) + "\\ZRDDS-2.5.0");
    }();
    return value;
}

// 启动 zrddsgen 或 Adapter 构建脚本，并把 stdout/stderr 合并写入日志文件。
// 函数同步等待最多 120 秒；返回值表示进程是否成功启动，exit_code 表示工具结果。
inline bool run_process(
    const std::string& executable,
    const std::vector<std::string>& arguments,
    const std::string& working_directory,
    const std::string& log_path,
    int& exit_code)
{
    std::string command_line = "\"" + executable + "\"";
    for (std::size_t i = 0; i < arguments.size(); ++i)
        command_line += " \"" + arguments[i] + "\"";

    const std::wstring command_wide = ServiceUtils::utf8_to_wide(command_line);
    const std::wstring directory_wide = ServiceUtils::utf8_to_wide(working_directory);
    const std::wstring log_path_wide = ServiceUtils::utf8_to_wide(log_path);
    if (command_wide.empty() || directory_wide.empty() || log_path_wide.empty())
    {
        exit_code = ERROR_INVALID_PARAMETER;
        return false;
    }

    std::vector<wchar_t> command_buffer(command_wide.begin(), command_wide.end());
    command_buffer.push_back(L'\0');

    SECURITY_ATTRIBUTES attributes{};
    attributes.nLength = sizeof(attributes);
    attributes.bInheritHandle = TRUE;
    HANDLE log_file = CreateFileW(
        log_path_wide.c_str(),
        GENERIC_WRITE,
        FILE_SHARE_READ,
        &attributes,
        CREATE_ALWAYS,
        FILE_ATTRIBUTE_NORMAL,
        NULL);
    if (log_file == INVALID_HANDLE_VALUE)
    {
        exit_code = static_cast<int>(GetLastError());
        return false;
    }

    STARTUPINFOW startup{};
    startup.cb = sizeof(startup);
    startup.dwFlags = STARTF_USESTDHANDLES;
    startup.hStdOutput = log_file;
    startup.hStdError = log_file;
    PROCESS_INFORMATION process{};
    if (!CreateProcessW(
            NULL,
            command_buffer.data(),
            NULL,
            NULL,
            TRUE,
            CREATE_NO_WINDOW,
            NULL,
            directory_wide.c_str(),
            &startup,
            &process))
    {
        CloseHandle(log_file);
        exit_code = static_cast<int>(GetLastError());
        return false;
    }

    const DWORD wait_result = WaitForSingleObject(process.hProcess, 120000);
    if (wait_result == WAIT_TIMEOUT)
    {
        // 这里只终止本函数刚创建的构建工具进程，防止超时进程继续占用产物。
        TerminateProcess(process.hProcess, 124);
        WaitForSingleObject(process.hProcess, 5000);
    }
    else if (wait_result == WAIT_FAILED)
    {
        // 等待失败时无法再判断子进程何时会写完日志或产物，因此先回收它，
        // 再把 Windows 错误码返回给调用者，不能误报为正常编译退出码。
        const DWORD wait_error = GetLastError();
        TerminateProcess(process.hProcess, 125);
        WaitForSingleObject(process.hProcess, 5000);
        CloseHandle(process.hThread);
        CloseHandle(process.hProcess);
        CloseHandle(log_file);
        exit_code = static_cast<int>(wait_error);
        return false;
    }

    DWORD process_exit_code = 1;
    if (!GetExitCodeProcess(process.hProcess, &process_exit_code))
    {
        process_exit_code = GetLastError();
    }
    CloseHandle(process.hThread);
    CloseHandle(process.hProcess);
    CloseHandle(log_file);
    exit_code = static_cast<int>(process_exit_code);
    return true;
}

inline std::string make_error(
    const std::string& stage,
    const std::string& error,
    const std::string& hint = std::string(),
    int exit_code = 0,
    const std::string& log_path = std::string())
{
    std::ostringstream result;
    result << "{\"ok\":false,\"stage\":\"" << ServiceUtils::escape_json(stage)
           << "\",\"error\":\"" << ServiceUtils::escape_json(error) << "\"";
    if (!hint.empty())
        result << ",\"hint\":\"" << ServiceUtils::escape_json(hint) << "\"";
    if (exit_code != 0)
        result << ",\"exit_code\":" << exit_code;
    if (!log_path.empty())
        result << ",\"log_path\":\"" << ServiceUtils::escape_json(log_path) << "\"";
    result << "}\n";
    return result.str();
}

inline std::string adapter_build_script(
    const std::string& type_name,
    const std::string& artifact,
    const std::string& dll_path)
{
    // 只编译 zrddsgen 产物和额外 Adapter 翻译单元，不创建或维护 VS 子项目。
    const std::string& sdk_root = zrdds_home();
    std::ostringstream script;
    script << "@echo off\r\nsetlocal\r\n"
           << "set \"VCVARS64=%DDSMCP_VCVARS64_PATH%\"\r\n"
           << "if defined VCVARS64 goto vcvars_ready\r\n"
           << "set \"VSWHERE=%ProgramFiles(x86)%\\Microsoft Visual Studio\\Installer\\vswhere.exe\"\r\n"
           << "if not exist \"%VSWHERE%\" exit /b 2\r\n"
           << "for /f \"usebackq delims=\" %%I in (`\"%VSWHERE%\" -latest -products * "
              "-requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 "
              "-find VC\\Auxiliary\\Build\\vcvars64.bat`) do set \"VCVARS64=%%I\"\r\n"
           << ":vcvars_ready\r\n"
           << "if not exist \"%VCVARS64%\" exit /b 2\r\n"
           << "call \"%VCVARS64%\"\r\n"
           << "if errorlevel 1 exit /b %errorlevel%\r\n"
           << "cl /nologo /LD /EHsc /std:c++17 /MDd /Zi "
           << "/D_ZRDDSCPPINTERFACE /DZRDDSTYPEADAPTER_EXPORTS "
           << "/I \"" << artifact << "\" "
           << "/I \"" << sdk_root << "\\include\\CPlusPlusInterface\" "
           << "/I \"" << sdk_root << "\\include\\ZRDDSCoreInterface\" "
           << "\"adapter_entry.cpp\" \"" << type_name << ".cpp\" \""
           << type_name << "TypeSupport.cpp\" /link /DLL "
           << "/LIBPATH:\"" << sdk_root << "\\lib\" "
           << "ZRDDSCppzd_VS2015.lib Advapi32.lib "
           << "/OUT:\"" << dll_path << "\"\r\n"
           << "exit /b %errorlevel%\r\n";
    return script.str();
}

inline bool file_exists(const std::string& path)
{
    const DWORD attributes = GetFileAttributesA(path.c_str());
    return attributes != INVALID_FILE_ATTRIBUTES &&
           (attributes & FILE_ATTRIBUTE_DIRECTORY) == 0;
}

// 同名类型采用整目录替换。递归目标由调用者固定为 work/<合法 struct 名>。
inline bool remove_directory_tree(const std::wstring& directory, std::string& error)
{
    const std::wstring pattern = directory + L"\\*";
    WIN32_FIND_DATAW entry{};
    HANDLE search = FindFirstFileW(pattern.c_str(), &entry);
    if (search == INVALID_HANDLE_VALUE)
    {
        const DWORD code = GetLastError();
        if (code == ERROR_FILE_NOT_FOUND || code == ERROR_PATH_NOT_FOUND)
            return true;
        error = "无法读取产物目录，Windows 错误码: " + std::to_string(code);
        return false;
    }

    bool success = true;
    DWORD enumeration_error = ERROR_SUCCESS;
    do
    {
        const std::wstring name(entry.cFileName);
        if (name == L"." || name == L"..")
            continue;

        const std::wstring child = directory + L"\\" + name;
        if ((entry.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0)
        {
            if (!remove_directory_tree(child, error) || !RemoveDirectoryW(child.c_str()))
            {
                if (error.empty())
                    error = "无法删除产物子目录，Windows 错误码: " +
                            std::to_string(GetLastError());
                success = false;
                break;
            }
        }
        else if (!DeleteFileW(child.c_str()))
        {
            error = "无法删除已有产物文件，Windows 错误码: " +
                    std::to_string(GetLastError());
            success = false;
            break;
        }
    } while (FindNextFileW(search, &entry));

    enumeration_error = GetLastError();
    FindClose(search);
    if (!success)
        return false;
    if (enumeration_error != ERROR_NO_MORE_FILES)
    {
        error = "遍历产物目录失败，Windows 错误码: " +
                std::to_string(enumeration_error);
        return false;
    }
    return true;
}

inline bool reset_artifact_directory(const std::string& path, std::string& error)
{
    const std::wstring directory = ServiceUtils::utf8_to_wide(path);
    if (directory.empty())
    {
        error = "产物目录路径不是有效的 UTF-8";
        return false;
    }

    const std::size_t separator = directory.find_last_of(L"\\/");
    if (separator != std::wstring::npos)
    {
        const std::wstring parent = directory.substr(0, separator);
        if (CreateDirectoryW(parent.c_str(), NULL) == 0 &&
            GetLastError() != ERROR_ALREADY_EXISTS)
        {
            error = "无法创建产物根目录，Windows 错误码: " +
                    std::to_string(GetLastError());
            return false;
        }
    }

    const DWORD attributes = GetFileAttributesW(directory.c_str());
    if (attributes != INVALID_FILE_ATTRIBUTES &&
        (attributes & FILE_ATTRIBUTE_DIRECTORY) != 0)
    {
        if (!remove_directory_tree(directory, error) ||
            !RemoveDirectoryW(directory.c_str()))
        {
            if (error.empty())
                error = "无法删除已有产物目录，Windows 错误码: " +
                        std::to_string(GetLastError());
            return false;
        }
    }
    else if (attributes != INVALID_FILE_ATTRIBUTES)
    {
        error = "产物路径已存在但不是目录";
        return false;
    }

    if (CreateDirectoryW(directory.c_str(), NULL) == 0 &&
        GetLastError() != ERROR_ALREADY_EXISTS)
    {
        error = "无法创建产物目录，Windows 错误码: " +
                std::to_string(GetLastError());
        return false;
    }
    return true;
}

inline std::string prepare_idl(
    const std::string& idl,
    const std::function<bool()>& cancellation_requested = std::function<bool()>(),
    const std::function<void(int)>& report_progress = std::function<void(int)>())
{
    const auto cancelled = [&cancellation_requested]()
    {
        return cancellation_requested && cancellation_requested();
    };
    const auto progress = [&report_progress](int value)
    {
        if (report_progress) report_progress(value);
    };

    if (cancelled())
        return make_error("cancelled", "IDL task was cancelled before validation");
    progress(5);
    if (idl.size() > MAX_IDL_SIZE)
        return make_error("validate", "IDL 超过大小限制", "最大允许 128 KB");

    IdlAdapter::Schema schema;
    std::string error;
    std::string hint;
    if (!IdlAdapter::parse_schema(idl, schema, error, hint))
        return make_error("validate", error, hint);
    const std::string& type_name = schema.target_type;
    progress(10);
    if (cancelled())
        return make_error("cancelled", "IDL task was cancelled after validation");

    // work 目录只使用已验证的 struct 标识符，不接受客户端目录片段。
    const std::string artifact =
        service_root() + "\\work\\" + type_name;
    std::string directory_error;
    if (!reset_artifact_directory(artifact, directory_error))
        return make_error(
            "artifact",
            directory_error,
            "如果 DLL 正在被 DDSService 使用，请先卸载适配器后再重新生成");
    progress(15);

    const std::string idl_path = artifact + "\\" + type_name + ".idl";
    std::ofstream(idl_path, std::ios::binary) << idl;

    int exit_code = 1;
    const std::string generator =
        zrdds_home() + "\\bin\\ZRDDSGen\\zrddsgen.exe";
    const std::string generator_log = artifact + "\\zrddsgen.log";
    const bool generator_started = run_process(
        generator,
        {"-input_idl", idl_path, "-output_dir", artifact, "-language", "C++"},
        artifact,
        generator_log,
        exit_code);
    if (!generator_started || exit_code != 0)
        return make_error(
            "zrddsgen",
            "zrddsgen 执行失败",
            "请查看 zrddsgen.log",
            exit_code,
            generator_log);
    progress(45);
    if (cancelled())
        return make_error("cancelled", "IDL task was cancelled after zrddsgen completed");

    std::ofstream(artifact + "\\adapter_api.h", std::ios::binary)
        << IdlAdapter::generate_adapter_header();
    std::ofstream(artifact + "\\adapter_entry.cpp", std::ios::binary)
        << IdlAdapter::generate_adapter_source(schema);

    const std::string dll_path =
        artifact + "\\ZrddsTypeAdapter_" + type_name + ".dll";
    const std::string script_path = artifact + "\\build_adapter.cmd";
    std::ofstream(script_path, std::ios::binary)
        << adapter_build_script(type_name, artifact, dll_path);
    progress(55);
    if (cancelled())
        return make_error("cancelled", "IDL task was cancelled before compilation");

    const std::string build_log = artifact + "\\build.log";
    exit_code = 1;
    const bool build_started = run_process(
        "C:\\Windows\\System32\\cmd.exe",
        {"/d", "/s", "/c", script_path},
        artifact,
        build_log,
        exit_code);
    if (!build_started || exit_code != 0)
        return make_error(
            "compile",
            "TypeAdapter DLL 编译失败",
            "请查看 build.log；服务使用 cl.exe 和 link.exe 直接编译",
            exit_code,
            build_log);
    if (!file_exists(dll_path))
        return make_error(
            "compile",
            "编译命令返回成功但未找到 DLL",
            "请查看 build.log 中 cl.exe 和 link.exe 的输出",
            0,
            build_log);
    progress(95);
    if (cancelled())
        return make_error("cancelled", "IDL task was cancelled after compilation");

    std::ofstream(artifact + "\\adapter_manifest.json", std::ios::binary)
        << "{\"type_name\":\"" << type_name
        << "\",\"artifact_dir\":\"" << ServiceUtils::escape_json(artifact)
        << "\",\"dll_path\":\"" << ServiceUtils::escape_json(dll_path)
        << "\",\"build_log_path\":\"" << ServiceUtils::escape_json(build_log)
        << "\",\"status\":\"built\"}";
    progress(100);

    return "{\"ok\":true,\"type_name\":\"" + type_name +
           "\",\"artifact_dir\":\"" + ServiceUtils::escape_json(artifact) +
           "\",\"dll_path\":\"" + ServiceUtils::escape_json(dll_path) +
           "\",\"build_log_path\":\"" + ServiceUtils::escape_json(build_log) +
           "\",\"status\":\"built\"}\n";
}

} // namespace IdlPipeline
