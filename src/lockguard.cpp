#include "lockguard.h"

#include <QDir>
#include <QLockFile>

namespace opm {

LockGuard::LockGuard(const Config &config, bool enabled)
    : m_config(config), m_enabled(enabled)
{
}

LockGuard::~LockGuard()
{
    release();
}

bool LockGuard::acquire(QString *error, QString *errorCode)
{
    if (!m_enabled)
        return true;
    if (m_locked)
        return true;
    if (!QDir().mkpath(m_config.dataDir)) {
        if (error)
            *error = QStringLiteral("cannot create data directory %1").arg(m_config.dataDir);
        if (errorCode)
            *errorCode = QStringLiteral("io_error");
        return false;
    }
    m_lock = std::make_unique<QLockFile>(m_config.lockPath());
    // A crashed process leaves a stale lock after 30s; that is long enough that
    // no live operation is mistaken for stale.
    m_lock->setStaleLockTime(30000);
    if (!m_lock->tryLock(m_config.lockTimeoutMs)) {
        if (error) {
            const QLockFile::LockError lockError = m_lock->error();
            if (lockError == QLockFile::LockFailedError)
                *error = QStringLiteral("state lock is busy at %1 (waited %2 ms); another omarchy-pm operation is running")
                             .arg(m_config.lockPath())
                             .arg(m_config.lockTimeoutMs);
            else
                *error = QStringLiteral("cannot acquire state lock at %1: %2")
                             .arg(m_config.lockPath(), m_lock->error() == QLockFile::PermissionError
                                                           ? QStringLiteral("permission denied")
                                                           : QStringLiteral("unknown lock error"));
        }
        if (errorCode)
            *errorCode = m_lock->error() == QLockFile::LockFailedError
                             ? QStringLiteral("lock_busy")
                             : QStringLiteral("io_error");
        m_lock.reset();
        return false;
    }
    m_locked = true;
    return true;
}

bool LockGuard::locked() const
{
    return m_locked;
}

void LockGuard::release()
{
    if (m_lock) {
        if (m_locked)
            m_lock->unlock();
        m_lock.reset();
    }
    m_locked = false;
}

} // namespace opm
