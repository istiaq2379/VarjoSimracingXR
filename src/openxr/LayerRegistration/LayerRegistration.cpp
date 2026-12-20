// Registration state, register and unregister (plan build step 3, IF-10).
#include "LayerRegistration.h"
#include "PathText.h"

#include <system_error>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace srxr::openxr {
namespace {

using detail::pathToUtf8;
using NativeString = std::filesystem::path::string_type;

bool isSeparator(NativeString::value_type c) { return c == '/' || c == '\\'; }

// Registry value names compare case-insensitively; '/' and '\' count as the same.
bool sameText(NativeString a, NativeString b)
{
    if (a.size() != b.size()) return false;
    for (auto& c : a) if (isSeparator(c)) c = '\\';
    for (auto& c : b) if (isSeparator(c)) c = '\\';
#ifdef _WIN32
    if (a.empty()) return true;
    return CompareStringOrdinal(a.data(), static_cast<int>(a.size()), b.data(), static_cast<int>(b.size()), TRUE) ==
           CSTR_EQUAL;
#else
    for (std::size_t k = 0; k < a.size(); ++k) {
        auto fold = [](NativeString::value_type c) { return (c >= 'A' && c <= 'Z') ? static_cast<NativeString::value_type>(c - 'A' + 'a') : c; };
        if (fold(a[k]) != fold(b[k])) return false;
    }
    return true;
#endif
}

// The file name of a registry value name. Split by hand: the names are Windows
// paths, and std::filesystem on other systems doesn't split at '\'.
NativeString fileNameOf(const NativeString& p)
{
    std::size_t k = p.size();
    while (k > 0 && !isSeparator(p[k - 1])) --k;
    return p.substr(k);
}

bool samePath(const std::filesystem::path& a, const std::filesystem::path& b) { return sameText(a.native(), b.native()); }

bool sameFileName(const std::filesystem::path& a, const std::filesystem::path& b)
{
    return sameText(fileNameOf(a.native()), fileNameOf(b.native()));
}

bool listOrFail(RegistryStore& store, std::vector<RegistryValue>& values, std::string& error)
{
    std::string why;
    if (store.listValues(values, why)) return true;
    error = "can't read the implicit API layers key: " + (why.empty() ? std::string("unknown error") : why);
    return false;
}

}  // namespace

const char* toString(RegistrationState state)
{
    switch (state) {
    case RegistrationState::NotRegistered: return "NotRegistered";
    case RegistrationState::RegisteredHere: return "RegisteredHere";
    case RegistrationState::RegisteredDisabled: return "RegisteredDisabled";
    case RegistrationState::RegisteredElsewhere: return "RegisteredElsewhere";
    case RegistrationState::QueryFailed: return "QueryFailed";
    }
    return "Unknown";
}

std::filesystem::path registrationPath(const std::filesystem::path& manifestJson)
{
    std::error_code ec;
    std::filesystem::path p = std::filesystem::absolute(manifestJson, ec);
    if (ec) p = manifestJson;
    p = p.lexically_normal();
    p.make_preferred();
    return p;
}

RegistrationStatus queryRegistration(RegistryStore& store, const std::filesystem::path& manifestJson)
{
    RegistrationStatus status;
    std::vector<RegistryValue> values;
    if (!listOrFail(store, values, status.error)) {
        status.state = RegistrationState::QueryFailed;
        return status;
    }
    const std::filesystem::path ours = registrationPath(manifestJson);
    bool enabled = false;
    bool disabled = false;
    for (const RegistryValue& v : values) {
        if (samePath(v.name, ours)) {
            if (v.isDword && v.data == 0) enabled = true;
            else disabled = true;
        } else if (sameFileName(v.name, ours)) {
            status.otherSimRacingXREntries.push_back(v.name);
        }
    }
    if (enabled) status.state = RegistrationState::RegisteredHere;
    else if (disabled) status.state = RegistrationState::RegisteredDisabled;
    else if (!status.otherSimRacingXREntries.empty()) status.state = RegistrationState::RegisteredElsewhere;
    else status.state = RegistrationState::NotRegistered;
    return status;
}

bool registerLayer(RegistryStore& store, const std::filesystem::path& manifestJson, std::string& error,
                   bool requireEnableEnvironment)
{
    error.clear();
    const std::filesystem::path ours = registrationPath(manifestJson);
    const std::string shown = pathToUtf8(ours);

    const LayerManifestInfo info = readLayerManifest(ours);
    if (!info.valid) {
        error = "not registered: " + info.error;
        return false;
    }
    if (requireEnableEnvironment && info.enableEnvironment.empty()) {
        error = "not registered: " + shown +
                " has no enable_environment, so the layer would load into every OpenXR app; "
                "build it with SRXR_LAYER_REQUIRE_ENABLE_ENV=ON for the development registration";
        return false;
    }
    std::string why;
    const std::filesystem::path library = layerLibraryFile(ours, info, why);
    if (library.empty()) {
        error = "not registered: " + shown + ": " + why;
        return false;
    }
    std::error_code ec;
    if (!std::filesystem::is_regular_file(library, ec)) {
        error = "not registered: library_path \"" + info.libraryPath + "\" in " + shown + " finds no file at " +
                pathToUtf8(library);
        return false;
    }

    std::vector<RegistryValue> values;
    if (!listOrFail(store, values, error)) {
        error = "not registered: " + error;
        return false;
    }
    if (!store.setDword(ours, 0, why)) {
        error = "not registered: can't write the implicit API layers key: " + why;
        return false;
    }

    // Only one SimRacingXR layer: remove every other copy of the manifest.
    std::string failures;
    for (const RegistryValue& v : values) {
        if (samePath(v.name, ours) || !sameFileName(v.name, ours)) continue;
        if (!store.deleteValue(v.name, why)) failures += "\n  " + pathToUtf8(v.name) + ": " + why;
    }
    if (!failures.empty()) {
        error = "registered " + shown + ", but these other SimRacingXR entries could not be removed:" + failures;
        return false;
    }
    return true;
}

bool unregisterLayer(RegistryStore& store, const std::filesystem::path& manifestJson, std::string& error,
                     bool allSimRacingXREntries)
{
    error.clear();
    const std::filesystem::path ours = registrationPath(manifestJson);
    std::vector<RegistryValue> values;
    if (!listOrFail(store, values, error)) return false;

    std::string why;
    std::string failures;
    for (const RegistryValue& v : values) {
        const bool remove = samePath(v.name, ours) || (allSimRacingXREntries && sameFileName(v.name, ours));
        if (!remove) continue;
        if (!store.deleteValue(v.name, why)) failures += "\n  " + pathToUtf8(v.name) + ": " + why;
    }
    if (!failures.empty()) {
        error = "these entries could not be removed:" + failures;
        return false;
    }
    return true;
}

}  // namespace srxr::openxr
