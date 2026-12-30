#include "BackgroundSync.h"
#include <utility>

void SyncControl::Cancel()
{
    std::lock_guard<std::mutex> lock(m_mutex);
    if (m_cancelled.exchange(true))
        return;
    if (m_interrupt)
        m_interrupt();
}

void SyncControl::Check() const
{
    if (m_cancelled.load())
        throw SyncCancelled();
}

void SyncControl::SetInterrupt(std::function<void()> interrupt)
{
    std::lock_guard<std::mutex> lock(m_mutex);
    m_interrupt = std::move(interrupt);
    if (m_cancelled.load() && m_interrupt)
        m_interrupt();
}

void SyncControl::ClearInterrupt()
{
    std::lock_guard<std::mutex> lock(m_mutex);
    m_interrupt = {};
}

BackgroundSync::~BackgroundSync()
{
    Cancel();
    if (m_thread.joinable())
        m_thread.join();
}

bool BackgroundSync::Start(Work work, std::function<void()> notify)
{
    JoinCompleted();
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        if (m_running || (m_hasEvent && m_event.completed))
            return false;
        m_control = std::make_shared<SyncControl>();
        m_hasEvent = false;
        m_running = true;
    }
    const auto control = m_control;
    auto publish = [this, notify](SyncEvent event) {
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            m_event = std::move(event);
            m_hasEvent = true;
            if (m_event.completed)
                m_running = false;
        }
        // Notification is only a wake-up; the owned event stays in this object.
        if (notify)
        {
            try { notify(); } catch (...) {}
        }
    };
    try
    {
        m_thread = std::thread([work = std::move(work), control, publish]() {
            SyncEvent event;
            try
            {
                event = work(control, [publish](SyncStage stage) {
                    SyncEvent update;
                    update.stage = stage;
                    publish(std::move(update));
                });
            }
            catch (const SyncCancelled&)
            {
                event.stage = SyncStage::Cancelled;
            }
            catch (const std::exception& error)
            {
                event.stage = control->IsCancelled() ? SyncStage::Cancelled : SyncStage::Failed;
                if (!control->IsCancelled()) event.error = error.what();
            }
            catch (...)
            {
                event.stage = SyncStage::Failed;
                event.error = "Unexpected synchronization failure.";
            }
            event.completed = true;
            publish(std::move(event));
        });
    }
    catch (...)
    {
        m_running = false;
        throw;
    }
    return true;
}

bool BackgroundSync::TakeEvent(SyncEvent& event)
{
    std::lock_guard<std::mutex> lock(m_mutex);
    if (!m_hasEvent)
        return false;
    event = std::move(m_event);
    m_hasEvent = false;
    return true;
}

void BackgroundSync::Cancel()
{
    if (m_control)
        m_control->Cancel();
}

void BackgroundSync::JoinCompleted()
{
    if (!IsRunning() && m_thread.joinable())
        m_thread.join();
}
