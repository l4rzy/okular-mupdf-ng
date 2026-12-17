// SPDX-FileCopyrightText: 2026 l4rzy <me@23ro.org>
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <KConfig>

inline bool syncConfig(KConfig& config)
{
#if KCONFIG_VERSION >= QT_VERSION_CHECK(6, 33, 0) // KConfig::sync() deprecated in 6.33.
    return config.syncNow();
#else // KCONFIG_VERSION >= QT_VERSION_CHECK(6, 33, 0)
    return config.sync();
#endif // KCONFIG_VERSION >= QT_VERSION_CHECK(6, 33, 0)
}
