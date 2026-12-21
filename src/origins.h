#pragma once

#include "paths.h"

#include <QMap>
#include <QString>

namespace opm {

struct OriginOverride {
    QString origin; // "custom" or "official"
    QString updatedAt;
};

// Explicit per-plugin origin overrides stored atomically in
// <data dir>/origins.json. Callers hold the state lock around read-modify-write.
class OriginStore {
public:
    explicit OriginStore(const Config &config) : m_config(config) {}

    // ok=false with error set means the file exists but is corrupt/unreadable.
    bool read(QMap<QString, OriginOverride> *overrides, QString *error = nullptr) const;
    bool write(const QMap<QString, OriginOverride> &overrides, QString *error = nullptr) const;
    bool exists() const;

private:
    Config m_config;
};

} // namespace opm
