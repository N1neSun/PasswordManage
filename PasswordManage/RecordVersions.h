#pragma once
#include <string>
struct PasswordColumnInfo;
std::string SealRecordVersion(const PasswordColumnInfo& record, const std::string& key);
PasswordColumnInfo OpenRecordVersion(const std::string& snapshot, const std::string& key);
bool SameRecordContents(const PasswordColumnInfo& left, const PasswordColumnInfo& right, const std::string& key);
