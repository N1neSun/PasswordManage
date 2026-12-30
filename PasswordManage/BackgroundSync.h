#pragma once

#include <atomic>
#include <exception>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <thread>

enum class SyncStage
{
    Idle, LoadingSettings, TestingConnection, Downloading, Merging, BackingUp,
    Uploading, Applying, SavingSnapshot, Succeeded, Failed, Cancelled,
    Disabled, NotConfigured, LocalChangesPending, ConnectionSucceeded, Conflicts, MigrationSucceeded
};

class SyncCancelled : public std::exception
{
public:
    const char* what() const noexcept override { return "Synchronization cancelled."; }
};

class SyncControl
{
public:
    void Cancel();
    void Check() const;
    bool IsCancelled() const noexcept { return m_cancelled.load(); }
    void SetInterrupt(std::function<void()> interrupt);
    void ClearInterrupt();
private:
    std::atomic<bool> m_cancelled{false};
    std::mutex m_mutex;
    std::function<void()> m_interrupt;
};

struct SyncEvent
{
    SyncStage stage = SyncStage::Idle;
    std::string error;
    bool completed = false;
    bool refreshViews = false;
};

// The worker owns no MFC windows. Only the UI thread consumes events and joins it.
class BackgroundSync
{
public:
    using Progress = std::function<void(SyncStage)>;
    using Work = std::function<SyncEvent(const std::shared_ptr<SyncControl>&, const Progress&)>;
    ~BackgroundSync();
    bool Start(Work work, std::function<void()> notify);
    bool IsRunning() const { return m_running.load(); }
    bool TakeEvent(SyncEvent& event);
    void Cancel();
    void JoinCompleted();
private:
    std::atomic<bool> m_running{false};
    std::mutex m_mutex;
    std::thread m_thread;
    std::shared_ptr<SyncControl> m_control;
    SyncEvent m_event;
    bool m_hasEvent = false;
};
