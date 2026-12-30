#pragma once
#include <map>
#include <string>

std::string Sha256Hex(const std::string& data);
std::string KeyedSha256Hex(const std::string& key, const std::string& data);
std::string SyncUtf8(const std::string& local);
std::string SyncLocal(const std::string& utf8);
std::string Option(const std::map<std::string, std::string>& options, const std::string& name,
                   const std::string& fallback = "");
bool IsS3(const std::map<std::string, std::string>& options);
std::string S3EncodePath(const std::string& utf8);
std::string S3Endpoint(const std::map<std::string, std::string>& options);
std::string S3ObjectUrl(const std::map<std::string, std::string>& options, bool bucketOnly = false);
std::map<std::string, std::string> SignS3(
    const std::string& method, const std::string& canonicalPath, const std::string& host,
    const std::string& body, const std::string& accessKey, const std::string& secretKey,
    const std::string& region, const std::string& timestamp, const std::string& sessionToken = "",
    std::map<std::string, std::string> headers = {});
std::string SyncStorageId(const std::map<std::string, std::string>& options);
void ValidateSyncOptions(const std::map<std::string, std::string>& options, bool requirePassphrase = true);
