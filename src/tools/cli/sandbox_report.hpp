// SPDX-FileCopyrightText: 2026 l4rzy <me@23ro.org>
// SPDX-License-Identifier: GPL-3.0-or-later

#ifndef MU_CLI_SANDBOX_REPORT_HPP
#define MU_CLI_SANDBOX_REPORT_HPP

#include <paperbox/model/sandbox_status.hpp>

#include <algorithm>
#include <cstddef>
#include <cstdio>
#include <ostream>
#include <string>
#include <string_view>

namespace Mu::Cli {

inline std::string_view protectionStateName(paperbox::model::ProtectionState state)
{
    using enum paperbox::model::ProtectionState;
    switch (state) {
    case Unknown:
        return "unknown";
    case Enforced:
        return "enforced";
    case Unavailable:
        return "unavailable";
    case Disabled:
        return "disabled";
    case Failed:
        return "failed";
    }
    return "unknown";
}

inline std::string_view protectionCategoryName(paperbox::model::ProtectionCategory category)
{
    using enum paperbox::model::ProtectionCategory;
    switch (category) {
    case Filesystem:
        return "filesystem";
    case Network:
        return "network";
    case Syscall:
        return "syscall";
    case Process:
        return "process";
    case Resources:
        return "resources";
    case Memory:
        return "memory";
    case Transport:
        return "transport";
    case Other:
        return "other";
    }
    return "other";
}

inline std::string_view isolationName(const paperbox::model::SandboxStatus& status)
{
    // Keep these labels consistent between the text and JSON reports.
    if (status.platform.empty() || status.profile.empty())
        return "unknown";
    if (status.isFullyHardened())
        return "full";
    if (status.isPartiallyActive())
        return "degraded";
    if (status.protections.empty() || std::ranges::any_of(status.protections, [](const auto& protection) {
            return protection.required && protection.state == paperbox::model::ProtectionState::Unknown;
        }))
        return "unknown";
    return "none";
}

inline std::string escapeJsonString(const std::string& value)
{
    std::string out;
    out.reserve(value.size() + 8);
    for (char c : value) {
        switch (c) {
        case '\"':
            out += "\\\"";
            break;
        case '\\':
            out += "\\\\";
            break;
        case '\n':
            out += "\\n";
            break;
        case '\r':
            out += "\\r";
            break;
        case '\t':
            out += "\\t";
            break;
        default:
            if (static_cast<unsigned char>(c) < 0x20) {
                char buf[7];
                std::snprintf(buf, sizeof(buf), "\\u%04x", static_cast<unsigned char>(c));
                out += buf;
            } else
                out += c;
        }
    }
    return out;
}

inline void printSandboxStatusHuman(std::ostream& out, const paperbox::model::SandboxStatus& status)
{
    const std::string_view isolation = isolationName(status);
    const auto branch = [](bool last) {
        return last ? "`- " : "|- ";
    };
    const auto indent = [](bool last) {
        return last ? "   " : "|  ";
    };

    out << "Sandbox: " << status.platform << '\n'
        << "|- profile: " << status.profile << '\n'
        << "|- isolation: " << isolation << '\n';

    std::size_t idWidth = 0;
    std::size_t stateWidth = 0;
    std::size_t requiredCount = 0;
    std::size_t enforcedCount = 0;
    for (const auto& protection : status.protections) {
        idWidth = std::max(idWidth, protection.id.size());
        stateWidth = std::max(stateWidth, protectionStateName(protection.state).size());
        if (protection.required) {
            ++requiredCount;
            if (protection.state == paperbox::model::ProtectionState::Enforced)
                ++enforcedCount;
        }
    }

    out << "|- protections";
    if (status.protections.empty())
        out << ": none\n";
    else {
        out << '\n';
        for (std::size_t i = 0; i < status.protections.size(); ++i) {
            const auto& protection = status.protections[i];
            const bool last = i + 1 == status.protections.size();
            const std::string_view state = protectionStateName(protection.state);
            out << "|  " << branch(last) << protection.id << ':' << std::string(idWidth - protection.id.size() + 1, ' ')
                << state << std::string(stateWidth - state.size() + 1, ' ')
                << (protection.required ? "required" : "optional") << "  "
                << protectionCategoryName(protection.category);
            if (!protection.version.empty())
                out << " version=" << protection.version;
            out << '\n';
            if (!protection.diagnostic.empty())
                out << "|  " << indent(last) << "`- " << protection.diagnostic << '\n';
        }
    }

    out << "|- diagnostics";
    if (status.diagnostics.empty())
        out << ": none\n";
    else {
        out << '\n';
        for (std::size_t i = 0; i < status.diagnostics.size(); ++i)
            out << "|  " << branch(i + 1 == status.diagnostics.size()) << status.diagnostics[i] << '\n';
    }

    std::string_view verdict = isolation;
    if (isolation == "full")
        verdict = "fully hardened";
    else if (isolation == "none")
        verdict = "unconfined";
    out << "`- result: ";
    if (isolation == "unknown")
        out << "unknown\n";
    else if (requiredCount == 0)
        out << verdict << " (no required protections reported)\n";
    else
        out << verdict << " (" << enforcedCount << '/' << requiredCount << " required protections enforced)\n";
    out.flush();
}

inline void printSandboxStatusJson(std::ostream& out, const paperbox::model::SandboxStatus& status)
{
    out << "{\"platform\":\"" << escapeJsonString(status.platform) << "\",\"profile\":\""
        << escapeJsonString(status.profile) << "\",\"isolation\":\"" << isolationName(status) << '\"'
        << ",\"policySatisfied\":" << (status.isFullyHardened() ? "true" : "false") << ",\"protections\":[";
    bool first = true;
    for (const auto& p : status.protections) {
        if (!first)
            out << ',';
        first = false;
        out << "{\"id\":\"" << escapeJsonString(p.id) << "\",\"category\":\"" << protectionCategoryName(p.category)
            << "\",\"state\":\"" << protectionStateName(p.state)
            << "\",\"required\":" << (p.required ? "true" : "false") << ",\"version\":\"" << escapeJsonString(p.version)
            << "\",\"diagnostic\":\"" << escapeJsonString(p.diagnostic) << "\"}";
    }
    out << "],\"diagnostics\":[";
    first = true;
    for (const auto& diagnostic : status.diagnostics) {
        if (!first)
            out << ',';
        first = false;
        out << '\"' << escapeJsonString(diagnostic) << '\"';
    }
    out << "]}\n";
    out.flush();
}

} // namespace Mu::Cli

#endif // MU_CLI_SANDBOX_REPORT_HPP
