#pragma once
#include <map>
#include <string>
#include <vector>
#include "BackgroundSync.h"
class SyncPassword
{
  public:
    SyncPassword();
    SyncPassword(std::map<std::string, std::string> options, int autoSync, std::string key);
    bool RunSync(const std::shared_ptr<SyncControl>& control = {}, const BackgroundSync::Progress& progress = {});
    bool TestConnection(const std::shared_ptr<SyncControl>& control = {});
    bool HasPendingLocalChanges() const { return m_localChangesPending; }
    bool LocalDatabaseChanged() const { return m_localApplied; }
    bool HasConflicts() const { return m_hasConflicts; }
    void RotatePassphrase(const std::string& previous, const std::shared_ptr<SyncControl>& control = {},
                          const BackgroundSync::Progress& progress = {});
    bool ReadSysncConfig();
    void SaveConfig() const;
    std::string m_strKey;
    std::map<std::string, std::string> m_WebDavOptions;
    int m_bAutoSync = 0;
  private:
    bool m_localChangesPending = false;
    bool m_localApplied = false;
    bool m_hasConflicts = false;
};
