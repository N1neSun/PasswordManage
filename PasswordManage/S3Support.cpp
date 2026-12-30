#include "S3Support.h"
#include <windows.h>
#include <openssl/sha.h>
#include <openssl/hmac.h>
#include <openssl/crypto.h>
#include <algorithm>
#include <cctype>
#include <stdexcept>

namespace
{
std::string Hex(const unsigned char* data, size_t size)
{
    const char* digits = "0123456789abcdef";
    std::string result;
    for (size_t i = 0; i < size; ++i)
    {
        result += digits[data[i] >> 4];
        result += digits[data[i] & 15];
    }
    return result;
}
std::string Hmac(const std::string& key, const std::string& value)
{
    unsigned char digest[EVP_MAX_MD_SIZE];
    unsigned int size = 0;
    if (!HMAC(EVP_sha256(), key.data(), static_cast<int>(key.size()),
              reinterpret_cast<const unsigned char*>(value.data()), value.size(), digest, &size))
        throw std::runtime_error("Cannot sign the S3 request.");
    return std::string(reinterpret_cast<const char*>(digest), size);
}
void SafeHeader(const std::string& value)
{
    if (value.find_first_of("\r\n") != std::string::npos || value.find('\0') != std::string::npos)
        throw std::runtime_error("Invalid S3 header value.");
}
}

std::string Sha256Hex(const std::string& data)
{
    unsigned char digest[SHA256_DIGEST_LENGTH];
    if (!SHA256(reinterpret_cast<const unsigned char*>(data.data()), data.size(), digest))
        throw std::runtime_error("Cannot compute the data fingerprint.");
    return Hex(digest, sizeof(digest));
}

std::string KeyedSha256Hex(const std::string& key, const std::string& data)
{
    if (key.empty()) throw std::runtime_error("A vault key is required for the record fingerprint.");
    const auto digest = Hmac(key, "PasswordManage conflict v1:" + data);
    return Hex(reinterpret_cast<const unsigned char*>(digest.data()), digest.size());
}

std::string SyncUtf8(const std::string& local)
{
    if (local.empty()) return {};
    int size = MultiByteToWideChar(CP_ACP, MB_ERR_INVALID_CHARS, local.data(), static_cast<int>(local.size()), nullptr, 0);
    if (!size) throw std::runtime_error("Invalid local text.");
    std::wstring wide(size, L'\0');
    MultiByteToWideChar(CP_ACP, MB_ERR_INVALID_CHARS, local.data(), static_cast<int>(local.size()), &wide[0], size);
    size = WideCharToMultiByte(CP_UTF8, 0, wide.data(), static_cast<int>(wide.size()), nullptr, 0, nullptr, nullptr);
    std::string result(size, '\0');
    WideCharToMultiByte(CP_UTF8, 0, wide.data(), static_cast<int>(wide.size()), &result[0], size, nullptr, nullptr);
    return result;
}

std::string SyncLocal(const std::string& utf8)
{
    if (utf8.empty()) return {};
    int size = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, utf8.data(), static_cast<int>(utf8.size()), nullptr, 0);
    if (!size) throw std::runtime_error("Invalid UTF-8 text.");
    if (GetACP() == CP_UTF8) return utf8;
    std::wstring wide(size, L'\0');
    MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, utf8.data(), static_cast<int>(utf8.size()), &wide[0], size);
    BOOL substituted = FALSE;
    size = WideCharToMultiByte(CP_ACP, WC_NO_BEST_FIT_CHARS, wide.data(), static_cast<int>(wide.size()), nullptr, 0, nullptr, &substituted);
    if (!size || substituted) throw std::runtime_error("Text cannot be represented in the Windows code page.");
    std::string result(size, '\0');
    WideCharToMultiByte(CP_ACP, WC_NO_BEST_FIT_CHARS, wide.data(), static_cast<int>(wide.size()), &result[0], size, nullptr, &substituted);
    if (substituted) throw std::runtime_error("Text cannot be represented in the Windows code page.");
    return result;
}

std::string Option(const std::map<std::string, std::string>& options, const std::string& name,
                   const std::string& fallback)
{
    const auto found = options.find(name);
    return found == options.end() ? fallback : found->second;
}
bool IsS3(const std::map<std::string, std::string>& options) { return Option(options, "backend", "webdav") == "s3"; }

std::string S3EncodePath(const std::string& utf8)
{
    const char* digits = "0123456789ABCDEF";
    std::string result;
    for (unsigned char byte : utf8)
    {
        if ((byte >= 'A' && byte <= 'Z') || (byte >= 'a' && byte <= 'z') ||
            (byte >= '0' && byte <= '9') || byte == '-' || byte == '_' || byte == '.' || byte == '~' || byte == '/')
            result += static_cast<char>(byte);
        else
        {
            result += '%'; result += digits[byte >> 4]; result += digits[byte & 15];
        }
    }
    return result;
}
std::string S3Endpoint(const std::map<std::string, std::string>& options)
{
    auto endpoint = Option(options, "s3_endpoint");
    const auto region = Option(options, "s3_region", "us-east-1");
    if (endpoint.empty()) endpoint = "https://s3." + region + (region.compare(0, 3, "cn-") == 0 ? ".amazonaws.com.cn" : ".amazonaws.com");
    while (!endpoint.empty() && endpoint.back() == '/') endpoint.pop_back();
    if (endpoint.compare(0, 8, "https://") != 0 || endpoint.find_first_of("?#\r\n") != std::string::npos ||
        endpoint.find('/', 8) != std::string::npos || endpoint.find('@', 8) != std::string::npos)
        throw std::runtime_error("S3 endpoint must be an HTTPS origin without a path or embedded credentials.");
    return endpoint;
}
std::string S3ObjectUrl(const std::map<std::string, std::string>& options, bool bucketOnly)
{
    const auto bucket = Option(options, "s3_bucket");
    if (bucket.empty() || bucket.find_first_not_of("abcdefghijklmnopqrstuvwxyz0123456789.-") != std::string::npos)
        throw std::runtime_error("Invalid S3 bucket name.");
    const auto key = Option(options, "s3_key", "Password/SyncData");
    if (!bucketOnly && key.empty()) throw std::runtime_error("Enter an S3 object key.");
    if (SyncUtf8(key).size() > 1024) throw std::runtime_error("S3 object keys are limited to 1024 UTF-8 bytes.");
    return S3Endpoint(options) + "/" + bucket + (bucketOnly ? "" : "/" + S3EncodePath(SyncUtf8(key)));
}

std::map<std::string, std::string> SignS3(
    const std::string& method, const std::string& canonicalPath, const std::string& host,
    const std::string& body, const std::string& accessKey, const std::string& secretKey,
    const std::string& region, const std::string& timestamp, const std::string& sessionToken,
    std::map<std::string, std::string> headers)
{
    if (accessKey.empty() || secretKey.empty() || region.empty() || timestamp.size() != 16)
        throw std::runtime_error("Complete the S3 access key, secret key and region.");
    SafeHeader(accessKey); SafeHeader(secretKey); SafeHeader(region); SafeHeader(sessionToken); SafeHeader(host);
    const auto payloadHash = Sha256Hex(body);
    headers["host"] = host;
    headers["x-amz-date"] = timestamp;
    headers["x-amz-content-sha256"] = payloadHash;
    if (!sessionToken.empty()) headers["x-amz-security-token"] = sessionToken;
    std::string canonicalHeaders, signedHeaders;
    for (const auto& header : headers)
    {
        SafeHeader(header.first); SafeHeader(header.second);
        if (!signedHeaders.empty()) signedHeaders += ';';
        signedHeaders += header.first;
        canonicalHeaders += header.first + ":" + header.second + "\n";
    }
    const auto date = timestamp.substr(0, 8);
    const auto scope = date + "/" + region + "/s3/aws4_request";
    const auto canonical = method + "\n" + canonicalPath + "\n\n" + canonicalHeaders + "\n" + signedHeaders + "\n" + payloadHash;
    auto key = Hmac("AWS4" + secretKey, date);
    key = Hmac(key, region); key = Hmac(key, "s3"); key = Hmac(key, "aws4_request");
    const auto signature = Hmac(key, "AWS4-HMAC-SHA256\n" + timestamp + "\n" + scope + "\n" + Sha256Hex(canonical));
    OPENSSL_cleanse(&key[0], key.size());
    headers["authorization"] = "AWS4-HMAC-SHA256 Credential=" + accessKey + "/" + scope +
                                ",SignedHeaders=" + signedHeaders + ",Signature=" + Hex(
                                    reinterpret_cast<const unsigned char*>(signature.data()), signature.size());
    return headers;
}

std::string SyncStorageId(const std::map<std::string, std::string>& options)
{
    if (IsS3(options)) return Sha256Hex("s3:" + S3ObjectUrl(options));
    auto endpoint = Option(options, "webdav_hostname");
    while (!endpoint.empty() && endpoint.back() == '/') endpoint.pop_back();
    return Sha256Hex("webdav:" + endpoint + "/Password/SyncData");
}

void ValidateSyncOptions(const std::map<std::string, std::string>& options, bool requirePassphrase)
{
    const auto backend = Option(options, "backend", "webdav");
    if (backend != "webdav" && backend != "s3") throw std::runtime_error("Unsupported synchronization backend.");
    if (requirePassphrase && Option(options, "sync_passphrase", Option(options, "webdav_password")).empty())
        throw std::runtime_error("Enter a separate synchronization passphrase.");
    if (IsS3(options))
    {
        S3ObjectUrl(options);
        if (Option(options, "s3_access_key").empty() || Option(options, "s3_secret_key").empty() ||
            Option(options, "s3_region", "us-east-1").empty())
            throw std::runtime_error("Complete the S3 credentials and region.");
        for (const auto* name : {"s3_access_key", "s3_secret_key", "s3_session_token", "s3_region"})
            SafeHeader(Option(options, name));
    }
    else
    {
        const auto url = Option(options, "webdav_hostname");
        const auto authorityEnd = url.find('/', 8);
        if (url.size() <= 8 || url.compare(0, 8, "https://") != 0 || url.find_first_of("?#\r\n") != std::string::npos ||
            url.substr(8, authorityEnd == std::string::npos ? authorityEnd : authorityEnd - 8).find('@') != std::string::npos)
            throw std::runtime_error("WebDAV requires an HTTPS URL without embedded credentials, a query or fragment.");
        if (Option(options, "webdav_username").empty() || Option(options, "webdav_password").empty() ||
            Option(options, "webdav_username").find(':') != std::string::npos)
            throw std::runtime_error("Complete the WebDAV username and password; the username cannot contain a colon.");
        SafeHeader(Option(options, "webdav_username")); SafeHeader(Option(options, "webdav_password"));
    }
}
