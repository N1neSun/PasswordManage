#include "TrustedHttp.h"
#include "S3Support.h"
#include "util.h"
#include <windows.h>
#include <algorithm>
#include <stdexcept>

namespace
{
struct Handle
{
    HANDLE value = nullptr;
    ~Handle() { Close(); }
    void Close() { if (value && value != INVALID_HANDLE_VALUE) CloseHandle(value); value = nullptr; }
};
struct Process
{
    HANDLE value = nullptr;
    ~Process()
    {
        if (!value) return;
        if (WaitForSingleObject(value, 0) == WAIT_TIMEOUT)
        { TerminateProcess(value, 1); WaitForSingleObject(value, 2000); }
        CloseHandle(value);
    }
};
struct Files
{
    std::string input, output, headers;
    ~Files() { DeleteFileA(input.c_str()); DeleteFileA(output.c_str()); DeleteFileA(headers.c_str()); }
};
struct Interrupt
{
    std::shared_ptr<SyncControl> control;
    ~Interrupt() { if (control) control->ClearInterrupt(); }
};
std::string QuoteConfig(const std::string& text)
{
    std::string out = "\"";
    for (char c : text)
    {
        if (c == '\r' || c == '\n' || c == '\0') throw std::runtime_error("Invalid HTTPS request configuration.");
        if (c == '\\' || c == '"') out += '\\';
        out += c;
    }
    return out + '"';
}
std::string WideUtf8(const std::wstring& text)
{
    if (text.empty()) return {};
    int size = WideCharToMultiByte(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), nullptr, 0, nullptr, nullptr);
    std::string out(size, '\0');
    WideCharToMultiByte(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), &out[0], size, nullptr, nullptr);
    return out;
}
std::string ReadLimited(const std::string& file, unsigned long long limit)
{
    WIN32_FILE_ATTRIBUTE_DATA data;
    if (!GetFileAttributesExA(file.c_str(), GetFileExInfoStandard, &data))
        throw std::runtime_error("Cannot read the HTTPS response file.");
    const auto size = (static_cast<unsigned long long>(data.nFileSizeHigh) << 32) | data.nFileSizeLow;
    if (size > limit) throw std::runtime_error("HTTPS response exceeds the size limit.");
    std::string out;
    if (!ReadFileToString(file.c_str(), out)) throw std::runtime_error("Cannot read the HTTPS response.");
    return out;
}
}

TrustedHttpResponse TrustedHttpsRequest(const std::string& url, const std::string& method,
    const std::wstring& headers, const std::string& body, const std::string& caFile,
    const std::shared_ptr<SyncControl>& control)
{
    if (url.compare(0, 8, "https://") != 0) throw std::runtime_error("HTTPS is required.");
    if (control) control->Check();
    wchar_t directory[MAX_PATH];
    if (!GetSystemDirectoryW(directory, MAX_PATH)) throw std::runtime_error("Cannot find Windows HTTPS support.");
    const std::wstring executable = std::wstring(directory) + L"\\curl.exe";
    if (GetFileAttributesW(executable.c_str()) == INVALID_FILE_ATTRIBUTES)
        throw std::runtime_error("Private CA support requires the Windows-supplied curl.exe.");
    char uuid[KEY_MAX_LEN] = {};
    if (!CreateUUID(uuid)) throw std::runtime_error("Cannot create a transport file name.");
    const auto prefix = AppDataPath((std::string("SyncData.http.") + uuid).c_str());
    Files files{prefix + ".input", prefix + ".output", prefix + ".headers"};
    if (!body.empty() && !WriteStringToFile(files.input.c_str(), body))
        throw std::runtime_error("Cannot prepare the encrypted HTTPS upload.");
    std::string config = "url = " + QuoteConfig(SyncUtf8(url)) + "\nrequest = " + QuoteConfig(method) +
        "\ncacert = " + QuoteConfig(SyncUtf8(caFile)) + "\noutput = " + QuoteConfig(SyncUtf8(files.output)) +
        "\ndump-header = " + QuoteConfig(SyncUtf8(files.headers)) +
        "\nconnect-timeout = 10\nmax-time = 45\nmax-filesize = 67108864\nsilent\nshow-error\npath-as-is\n";
    config += "write-out = \"PMG_HTTP_STATUS:%{http_code}\"\n";
    if (method == "HEAD") config += "head\n";
    if (!body.empty()) config += "data-binary = " + QuoteConfig("@" + SyncUtf8(files.input)) + "\n";
    size_t offset = 0;
    while (offset < headers.size())
    {
        const auto end = headers.find(L"\r\n", offset);
        const auto line = headers.substr(offset, end == std::wstring::npos ? end : end - offset);
        if (!line.empty()) config += "header = " + QuoteConfig(WideUtf8(line)) + "\n";
        if (end == std::wstring::npos) break;
        offset = end + 2;
    }
    SECURITY_ATTRIBUTES attributes = {sizeof(attributes), nullptr, TRUE};
    Handle inputRead, inputWrite, outputRead, outputWrite;
    if (!CreatePipe(&inputRead.value, &inputWrite.value, &attributes, 0) ||
        !CreatePipe(&outputRead.value, &outputWrite.value, &attributes, 0))
        throw std::runtime_error("Cannot initialize the HTTPS transport.");
    SetHandleInformation(inputWrite.value, HANDLE_FLAG_INHERIT, 0);
    SetHandleInformation(outputRead.value, HANDLE_FLAG_INHERIT, 0);
    STARTUPINFOW startup = {}; startup.cb = sizeof(startup); startup.dwFlags = STARTF_USESTDHANDLES;
    startup.hStdInput = inputRead.value; startup.hStdOutput = startup.hStdError = outputWrite.value;
    PROCESS_INFORMATION child = {};
    wchar_t arguments[] = L"curl.exe -q --config -";
    if (!CreateProcessW(executable.c_str(), arguments, nullptr, nullptr, TRUE, CREATE_NO_WINDOW, nullptr, nullptr, &startup, &child))
        throw std::runtime_error("Cannot start the private-CA HTTPS transport.");
    Process process; process.value = child.hProcess; CloseHandle(child.hThread);
    inputRead.Close(); outputWrite.Close();
    Interrupt registration{control};
    if (control) control->SetInterrupt([handle = process.value]() { TerminateProcess(handle, ERROR_CANCELLED); });
    DWORD written = 0;
    if (!WriteFile(inputWrite.value, config.data(), static_cast<DWORD>(config.size()), &written, nullptr) || written != config.size())
        throw std::runtime_error("Cannot configure the HTTPS transport.");
    inputWrite.Close();
    std::string statusText;
    char buffer[1024]; DWORD count = 0;
    while (WaitForSingleObject(process.value, 100) == WAIT_TIMEOUT)
    {
        if (control) control->Check();
        DWORD available = 0;
        while (PeekNamedPipe(outputRead.value, nullptr, 0, nullptr, &available, nullptr) && available)
        {
            if (!ReadFile(outputRead.value, buffer, (std::min)(available, static_cast<DWORD>(sizeof(buffer))), &count, nullptr)) break;
            if (statusText.size() + count > 65536) throw std::runtime_error("Unexpected HTTPS transport output.");
            statusText.append(buffer, count);
        }
    }
    if (control) control->Check();
    DWORD exitCode = 0; GetExitCodeProcess(process.value, &exitCode);
    while (ReadFile(outputRead.value, buffer, sizeof(buffer), &count, nullptr) && count)
    {
        if (statusText.size() + count > 65536) throw std::runtime_error("Unexpected HTTPS transport output.");
        statusText.append(buffer, count);
    }
    if (exitCode != 0) throw std::runtime_error("HTTPS request failed (curl " + std::to_string(exitCode) + "). Check the CA file, server name, certificate and network.");
    const auto marker = statusText.rfind("PMG_HTTP_STATUS:");
    if (marker == std::string::npos) throw std::runtime_error("Missing HTTPS response status.");
    TrustedHttpResponse response;
    response.status = static_cast<unsigned long>(std::stoul(statusText.substr(marker + 16)));
    response.body = ReadLimited(files.output, 64 * 1024 * 1024);
    auto rawHeaders = ReadLimited(files.headers, 1024 * 1024);
    offset = 0;
    while (offset < rawHeaders.size())
    {
        const auto end = rawHeaders.find('\n', offset);
        auto line = rawHeaders.substr(offset, end == std::string::npos ? end : end - offset);
        if (!line.empty() && line.back() == '\r') line.pop_back();
        auto lower = line;
        std::transform(lower.begin(), lower.end(), lower.begin(), [](unsigned char c) { return static_cast<char>(tolower(c)); });
        if (lower.compare(0, 5, "http/") == 0) response.etag.clear();
        if (lower.compare(0, 5, "etag:") == 0)
        {
            auto value = line.substr(5);
            const auto begin = value.find_first_not_of(" \t");
            value = begin == std::string::npos ? "" : value.substr(begin);
            const auto last = value.find_last_not_of(" \t");
            value = last == std::string::npos ? "" : value.substr(0, last + 1);
            response.etag.assign(value.begin(), value.end());
        }
        if (end == std::string::npos) break;
        offset = end + 1;
    }
    return response;
}
