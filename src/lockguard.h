#pragma once

#include "paths.h"

#include <QString>

#include <memory>

class QLockFile;

namespace opm {

// Exclusive cross-process lock at <data dir>/state.lock. Held for the whole
// duration of a mutating operation (including its read-modify-write of
// origins.json and history.json).
class LockGuard {
public:
    explicit LockGuard(const Config &config, bool enabled = true);
    ~LockGuard();

    LockGuard(const LockGuard &) = delete;
    LockGuard &operator=(const LockGuard &) = delete;

    bool acquire(QString *error = nullptr, QString *errorCode = nullptr);
    bool locked() const;
    void release();

private:
    Config m_config;
    bool m_enabled = true;
    bool m_locked = false;
    std::unique_ptr<QLockFile> m_lock;
};

} // namespace opm
