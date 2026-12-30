#include "RecordVersions.h"
#include "SqliteDatabase.h"
#include "util.h"
#include "common/json/json.hpp"
#include <stdexcept>

std::string SealRecordVersion(const PasswordColumnInfo& p, const std::string& key)
{
    using Json = nlohmann::json;
    auto encode = [](const std::string& text) { return base64_encode(text.data(), static_cast<int>(text.size())); };
    Json document = {{"id", p.PasswordId}, {"time", p.ModifiedAt}, {"deleted", p.Isdelete},
                     {"name", encode(p.Name)}, {"user", encode(p.Username)}, {"password", encode(p.Password)},
                     {"url", encode(p.Url)}, {"notes", encode(p.Notes)}, {"group", encode(p.GroupName)}};
    return EncryptPassword(key, document.dump());
}
PasswordColumnInfo OpenRecordVersion(const std::string& snapshot, const std::string& key)
{
    const auto j = nlohmann::json::parse(DecryptPassword(key, snapshot));
    PasswordColumnInfo p;
    p.PasswordId = j.at("id").get<std::string>();
    p.ModifiedAt = j.at("time").get<long long>();
    p.Isdelete = j.at("deleted").get<int>();
    p.Name = base64_decode(j.at("name").get<std::string>());
    p.Username = base64_decode(j.at("user").get<std::string>());
    p.Password = base64_decode(j.at("password").get<std::string>());
    p.Url = base64_decode(j.at("url").get<std::string>());
    p.Notes = base64_decode(j.at("notes").get<std::string>());
    p.GroupName = base64_decode(j.at("group").get<std::string>());
    if (p.PasswordId.empty() || p.ModifiedAt < 0 || (p.Isdelete != 0 && p.Isdelete != 1))
        throw std::runtime_error("Invalid archived record.");
    return p;
}
bool SameRecordContents(const PasswordColumnInfo& a, const PasswordColumnInfo& b, const std::string& key)
{
    return a.PasswordId == b.PasswordId && a.Name == b.Name && a.Username == b.Username &&
           a.Url == b.Url && a.Notes == b.Notes && a.GroupName == b.GroupName && a.Isdelete == b.Isdelete &&
           DecryptPassword(key, a.Password) == DecryptPassword(key, b.Password);
}
