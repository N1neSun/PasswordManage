#pragma once
#include <map>
#include <string>
#include <vector>
class SyncPassword
{
  public:
    SyncPassword();
    SyncPassword(std::map<std::string, std::string> options, int autoSync, std::string key);
    bool RunSync();
    bool TestConnection();
    bool ReadSysncConfig();
    void SaveConfig() const;
    std::string m_strKey;
    std::map<std::string, std::string> m_WebDavOptions;
    int m_bAutoSync = 0;
};
