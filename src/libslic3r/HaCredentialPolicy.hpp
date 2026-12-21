#pragma once
#include <string>
#include <stdexcept>
#include <string_view>
#include <algorithm>
#include <cctype>
#include <cstddef>
#include <map>
#include <filesystem>
#include <system_error>
#include <vector>
#include "nlohmann/json.hpp"

namespace Slic3r::HaCredentialPolicy {
inline std::string normalized_credential_directory(const std::string &directory)
{
    if (directory.empty()) return {};
    std::error_code error;
    auto path = std::filesystem::absolute(std::filesystem::u8path(directory), error);
    if (error) return directory;
    const auto resolved = std::filesystem::weakly_canonical(path, error);
    path = error ? path.lexically_normal() : resolved;
    if (path.filename().empty() && path.has_relative_path()) path = path.parent_path();
    return path.generic_u8string();
}

inline std::string credential_directory_identity(const std::string &directory)
{
    auto normalized = normalized_credential_directory(directory);
#ifdef _WIN32
    // Windows directory spelling is case insensitive; POSIX names remain case sensitive.
    std::transform(normalized.begin(), normalized.end(), normalized.begin(), [](unsigned char c) {
        return c >= 'A' && c <= 'Z' ? char(c + ('a' - 'A')) : char(c);
    });
#endif
    return normalized;
}

inline std::vector<std::string> credential_directory_aliases(const std::string &directory)
{
    const auto canonical = credential_directory_identity(directory);
    if (canonical.empty()) return {};
    std::vector<std::string> aliases{canonical};
    const auto add = [&](const std::string &candidate) {
        if (std::find(aliases.begin(), aliases.end(), candidate) == aliases.end() &&
            credential_directory_identity(candidate) == canonical)
            aliases.push_back(candidate);
    };
    // Only bounded spellings of this directory: never enumerate credential slots
    // or guess other data directories. Keep old entries for rollback.
    for (const auto &path : {directory, normalized_credential_directory(directory), canonical}) {
        add(path);
        add(path + '/');
#ifdef _WIN32
        auto native = path;
        std::replace(native.begin(), native.end(), '/', '\\');
        add(native);
        add(native + '\\');
#endif
    }
    return aliases;
}

inline bool valid_token(const std::string &token)
{
    if (token.empty() || token.size() > 8192) return false;
    for (unsigned char c : token) if (c <= 32 || c >= 127) return false;
    return true;
}

template<class Load, class Save>
std::string load_saved_token(const std::string &directory, Load load, Save save)
{
    const auto aliases = credential_directory_aliases(directory);
    for (std::size_t i = 0; i < aliases.size(); ++i) {
        auto token = load(aliases[i]);
        if (!valid_token(token)) continue;
        // A failed migration must not make an otherwise valid legacy login unusable.
        if (i != 0) save(aliases.front(), token);
        return token;
    }
    return {};
}

// The persisted materials URL is a server identity, not a wire route.
// Only these formerly used paths have defined aliases on the v1 contract.
inline bool route_starts(const std::string &value, const std::string &prefix)
{
    return value.compare(0, prefix.size(), prefix) == 0;
}
inline bool v1_uuid(const std::string &s)
{
    if (s.size() != 36) return false;
    for (std::size_t i = 0; i < s.size(); ++i) {
        const auto c = s[i];
        if (i == 8 || i == 13 || i == 18 || i == 23) {
            if (c != '-') return false;
        } else if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'))) return false;
    }
    return true;
}
inline bool inventory_command(const std::string &op)
{
    return op == "native_apply" || op == "provider_apply" ||
           op == "provider_delta" || op == "provider_job";
}
inline bool preheat_command(const std::string &op)
{
    return op == "request" || op == "cancel" || op == "skip" ||
           op == "retry" || op == "extend";
}
inline bool v1_operation(const std::string &op, bool has_query)
{
    if (op == "materials" || op == "inventory" || op == "inventory/pages" ||
        op == "profiles" || op == "profile-content" || op == "sync" ||
        op == "accounting" || op == "recovery") return true;
    if (has_query) return false;
    if (op == "capabilities" || op == "loading-recipes") return true;
    const std::string cmd_prefix = "inventory/commands/";
    if (route_starts(op, cmd_prefix)) return inventory_command(op.substr(cmd_prefix.size()));
    const std::string job_prefix = "print-jobs/";
    if (!route_starts(op, job_prefix) || op.size() <= job_prefix.size() + 36 ||
        !v1_uuid(op.substr(job_prefix.size(), 36))) return false;
    const auto tail = op.substr(job_prefix.size() + 36);
    if (tail == "/preheat") return true;
    const std::string preheat = "/preheat/";
    if (route_starts(tail, preheat)) return preheat_command(tail.substr(preheat.size()));
    const std::string transitions = "/transitions/";
    if (!route_starts(tail, transitions)) return false;
    const auto command = tail.substr(transitions.size());
    return command == "reserve_untracked" || command == "release_untracked" ||
           command == "prepare_print" || command == "dispatch_result" || command == "bind_external_id";
}
inline std::string origin(const std::string &url);
inline std::string rest_v1_url(const std::string &url)
{
    const auto scheme = url.find("://");
    const auto slash = scheme == std::string::npos ? std::string::npos : url.find('/', scheme + 3);
    if (slash == std::string::npos) throw std::invalid_argument("Invalid HA REST endpoint");
    const auto query = url.find('?', slash);
    const auto path = url.substr(slash, query == std::string::npos ? query : query - slash);
    const std::string v1 = "/api/quack_materials/v1/";
    if (route_starts(path, v1)) {
        if (origin(url).empty()) throw std::invalid_argument("Invalid HA REST endpoint");
        return url;
    }
    const std::string original = "/api/quack_materials/";
    const std::string demo = "/api/quack_material_demo/";
    auto op = route_starts(path, original) ? path.substr(original.size()) :
              route_starts(path, demo) ? path.substr(demo.size()) : std::string();
    if (op == "native_snapshot") op = "inventory/pages";
    else if (op == "profile") op = "profiles";
    else if (op == "profile_content") op = "profile-content";
    else if (route_starts(op, "action/")) op = "inventory/commands/" + op.substr(7);
    else if (route_starts(op, "preheat/")) {
        const auto tail = op.substr(8);
        const auto stop = tail.find('/');
        op = "print-jobs/" + tail.substr(0, stop) + "/preheat" +
             (stop == std::string::npos ? "" : tail.substr(stop));
    }
    const auto out = url.substr(0, slash) + v1 + op +
                     (query == std::string::npos ? "" : url.substr(query));
    if (origin(out).empty()) throw std::invalid_argument("Unsupported HA REST endpoint; no legacy request was sent");
    return out;
}
// Credentials belong to one server, and only to this integration's endpoints.
inline std::string origin(const std::string &url)
{
    if (url.size() > 2048 || url.find_first_of("\\#@") != std::string::npos) return {};
    for (unsigned char c : url) if (c <= 32 || c >= 127) return {};
    const auto separator = url.find("://");
    if (separator == std::string::npos) return {};
    auto scheme = url.substr(0, separator);
    std::transform(scheme.begin(), scheme.end(), scheme.begin(), [](unsigned char c) { return char(std::tolower(c)); });
    if (scheme != "https" && scheme != "http") return {};
    const auto slash = url.find('/', separator + 3);
    if (slash == std::string::npos) return {};
    auto authority = url.substr(separator + 3, slash - separator - 3);
    std::transform(authority.begin(), authority.end(), authority.begin(), [](unsigned char c) { return char(std::tolower(c)); });
    const auto query = url.find('?', slash);
    const auto path = url.substr(slash, query == std::string::npos ? query : query - slash);
    const std::string legacy = "/api/quack_material_demo/";
    const std::string original = "/api/quack_materials/";
    const std::string versioned = "/api/quack_materials/v1/";
    if (route_starts(path, versioned)) {
        if (!v1_operation(path.substr(versioned.size()), query != std::string::npos)) return {};
    } else {
        const auto prefix = route_starts(path, legacy) ? legacy :
                            route_starts(path, original) ? original : std::string();
        if (prefix.empty()) return {};
        const auto op = path.substr(prefix.size());
        const bool read = op == "materials" || op == "native_snapshot" || op == "profile" ||
                          op == "inventory" || op == "recovery";
        const bool action = route_starts(op, "action/") && op.size() > 7 &&
                            op.find_first_not_of("abcdefghijklmnopqrstuvwxyz_", 7) == std::string::npos;
        if (!read && !action) return {};
    }
    std::string host, port_text;
    if (!authority.empty() && authority[0] == '[') {
        const auto end = authority.find(']');
        if (end == std::string::npos) return {};
        host = authority.substr(0, end + 1);
        if (host != "[::1]") return {}; // Other hosts use their DNS name.
        if (end + 1 < authority.size()) {
            if (authority[end + 1] != ':') return {};
            port_text = authority.substr(end + 2);
            if (port_text.empty()) return {};
        }
    } else {
        const auto colon = authority.find(':');
        host = authority.substr(0, colon);
        if (colon != std::string::npos) {
            port_text = authority.substr(colon + 1);
            if (port_text.empty()) return {};
        }
        if (host.empty() || host.front() == '.' || host.back() == '.' ||
            host.find("..") != std::string::npos || host.find_first_not_of("abcdefghijklmnopqrstuvwxyz0123456789.-") != std::string::npos) return {};
    }
    unsigned port = scheme == "https" ? 443 : 80;
    if (!port_text.empty()) {
        if (port_text.size() > 5 || port_text.find_first_not_of("0123456789") != std::string::npos) return {};
        port = 0;
        for (char c : port_text) port = port * 10 + unsigned(c - '0');
        if (port == 0 || port > 65535) return {};
    }
    const bool loopback = host == "localhost" || host == "127.0.0.1" || host == "[::1]";
    if (scheme == "http" && !loopback && !(host == "homeassistant.local" && port == 8123)) return {};
    const bool default_port = (scheme == "https" && port == 443) || (scheme == "http" && port == 80);
    return scheme + "://" + host + (default_port ? "" : ":" + std::to_string(port));
}
inline bool same_origin(const std::string &left, const std::string &right)
{
    const auto value = origin(left);
    return !value.empty() && value == origin(right);
}

class LegacyEnvironmentOrigin {
public:
    void bind_initial(const std::string &endpoint) {
        if (m_bound) return;
        m_origin = origin(endpoint);
        m_bound = true;
    }
    bool allows(const std::string &endpoint) const { return !m_origin.empty() && m_origin == origin(endpoint); }
private:
    std::string m_origin;
    bool m_bound = false;
};

inline bool persisted_connection_matches(const std::string &serialized,
                                        const std::map<std::string, std::string> &expected)
{
    try {
        auto content = serialized;
        const std::string marker = "\n# MD5 checksum ";
        const auto footer = content.rfind(marker);
        if (footer != std::string::npos) {
            const auto checksum = content.substr(footer + marker.size());
            if (checksum.size() < 32 || checksum.substr(0, 32).find_first_not_of("0123456789abcdefABCDEF") != std::string::npos)
                return false;
            const auto ending = checksum.substr(32);
            if (!ending.empty() && ending != "\n" && ending != "\r\n") return false;
            content.resize(footer);
        }
        const auto saved = nlohmann::json::parse(content);
        const auto &app = saved.at("app");
        if (!app.is_object()) return false;
        for (const auto &item : expected) {
            if (!app.contains(item.first)) { if (!item.second.empty()) return false; continue; }
            const auto &value = app.at(item.first);
            if (value.is_boolean()) {
                if (item.second != (value.get<bool>() ? "true" : "false")) return false;
            } else if (value != item.second) return false;
        }
        return true;
    } catch (...) { return false; }
}
}
