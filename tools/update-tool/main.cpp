#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <dirent.h>
#include <fstream>
#include <iostream>
#include <sstream>
#include <string>
#include <sys/stat.h>
#include <vector>
#include "3rdparty/nlohmann/json.hpp"
#include "server/update/sha256.h"

namespace
{
    struct Version
    {
        int major = 0;
        int minor = 0;
        int patch = 0;
    };

    struct VersionInfo
    {
        std::string version;
        std::string min_version;
        std::string arch;
        std::string kernel_vermagic;
    };

    void Usage(const char *program)
    {
        std::cout << "Usage:\n"
                  << "  " << program << " verify-sha256 --file FILE --sha256 HASH\n"
                  << "  " << program << " verify-package --root DIR --extracted DIR\n"
                  << "  " << program << " write-state --file FILE --state STATE --root DIR [--target-json FILE] --message TEXT\n"
                  << "  " << program << " get-port --root DIR\n";
    }

    std::string ToLower(std::string value)
    {
        std::transform(value.begin(), value.end(), value.begin(),
                       [](unsigned char c)
                       { return static_cast<char>(std::tolower(c)); });
        return value;
    }

    std::string Trim(const std::string &value)
    {
        const size_t begin = value.find_first_not_of(" \t\r\n");
        if (begin == std::string::npos)
            return "";
        const size_t end = value.find_last_not_of(" \t\r\n");
        return value.substr(begin, end - begin + 1);
    }

    bool IsSha256Hex(const std::string &value)
    {
        if (value.size() != 64)
            return false;
        for (char c : value)
        {
            if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f')))
                return false;
        }
        return true;
    }

    bool ParseVersion(const std::string &value, Version *version)
    {
        if (version == nullptr)
            return false;
        int major = 0, minor = 0, patch = 0;
        char extra = 0;
        if (std::sscanf(value.c_str(), "%d.%d.%d%c", &major, &minor, &patch, &extra) != 3)
            return false;
        if (major < 0 || minor < 0 || patch < 0)
            return false;
        version->major = major;
        version->minor = minor;
        version->patch = patch;
        return true;
    }

    int CompareVersion(const Version &a, const Version &b)
    {
        if (a.major != b.major)
            return a.major < b.major ? -1 : 1;
        if (a.minor != b.minor)
            return a.minor < b.minor ? -1 : 1;
        if (a.patch != b.patch)
            return a.patch < b.patch ? -1 : 1;
        return 0;
    }

    bool ReadFile(const std::string &path, std::string *content)
    {
        std::ifstream file(path, std::ios::binary);
        if (!file.is_open())
            return false;
        std::ostringstream stream;
        stream << file.rdbuf();
        *content = stream.str();
        return true;
    }

    bool ReadJsonFile(const std::string &path, nlohmann::json *json_data, std::string *error)
    {
        std::ifstream file(path);
        if (!file.is_open())
        {
            if (error)
                *error = "cannot open " + path;
            return false;
        }
        try
        {
            file >> *json_data;
        }
        catch (const std::exception &e)
        {
            if (error)
                *error = "invalid json " + path + ": " + e.what();
            return false;
        }
        return true;
    }

    std::string GetStringField(const nlohmann::json &json_data, const char *key)
    {
        if (!json_data.is_object() || !json_data.contains(key) || !json_data[key].is_string())
            return "";
        return json_data[key].get<std::string>();
    }

    bool IsRegularFile(const std::string &path)
    {
        struct stat st;
        return stat(path.c_str(), &st) == 0 && S_ISREG(st.st_mode);
    }

    bool IsDirectory(const std::string &path)
    {
        struct stat st;
        return stat(path.c_str(), &st) == 0 && S_ISDIR(st.st_mode);
    }

    std::vector<std::string> ListJsonFiles(const std::string &dir)
    {
        std::vector<std::string> files;
        DIR *handle = opendir(dir.c_str());
        if (handle == nullptr)
            return files;
        struct dirent *entry = nullptr;
        while ((entry = readdir(handle)) != nullptr)
        {
            const std::string name(entry->d_name);
            if (name == "." || name == "..")
                continue;
            if (name.size() < 5 || name.compare(name.size() - 5, 5, ".json") != 0)
                continue;
            if (!IsRegularFile(dir + "/" + name))
                continue;
            files.push_back(name);
        }
        closedir(handle);
        std::sort(files.begin(), files.end());
        return files;
    }

    std::string ReadVermagicFromKo(const std::string &path)
    {
        std::string content;
        if (!ReadFile(path, &content))
            return "";
        const std::string needle = "vermagic=";
        size_t pos = 0;
        while ((pos = content.find(needle, pos)) != std::string::npos)
        {
            const size_t start = pos + needle.size();
            if (start < content.size() && std::isdigit(static_cast<unsigned char>(content[start])))
            {
                size_t end = start;
                while (end < content.size() &&
                       content[end] != '\0' && content[end] != '\n' && content[end] != '\r')
                    end++;
                return Trim(content.substr(start, end - start));
            }
            pos = start;
        }
        return "";
    }

    bool LoadVersionInfo(const std::string &path, VersionInfo *info, bool require_all, std::string *error)
    {
        nlohmann::json json_data;
        if (!ReadJsonFile(path, &json_data, error))
            return false;
        if (!json_data.is_object())
        {
            if (error)
                *error = "version.json must be an object: " + path;
            return false;
        }
        info->version = GetStringField(json_data, "version");
        info->min_version = GetStringField(json_data, "min_version");
        info->arch = GetStringField(json_data, "arch");
        info->kernel_vermagic = GetStringField(json_data, "kernel_vermagic");

        Version parsed;
        if (!ParseVersion(info->version, &parsed))
        {
            if (error)
                *error = "invalid version in " + path + ": '" + info->version + "'";
            return false;
        }
        if (require_all)
        {
            if (!ParseVersion(info->min_version, &parsed))
            {
                if (error)
                    *error = "invalid min_version in " + path + ": '" + info->min_version + "'";
                return false;
            }
            if (info->arch.empty())
            {
                if (error)
                    *error = "missing arch in " + path;
                return false;
            }
        }
        return true;
    }

    bool CompareConfigs(const std::string &root, const std::string &extracted, std::string *error)
    {
        const std::string installed_dir = root + "/configs";
        const std::string target_dir = extracted + "/vuprs/configs";
        if (!IsDirectory(installed_dir))
        {
            if (error)
                *error = "installed configs directory missing";
            return false;
        }
        if (!IsDirectory(target_dir))
        {
            if (error)
                *error = "package missing vuprs/configs";
            return false;
        }

        const std::vector<std::string> target_files = ListJsonFiles(target_dir);
        for (const std::string &name : target_files)
        {
            if (name == "array_config.json")
                continue;
            const std::string installed_file = installed_dir + "/" + name;
            const std::string target_file = target_dir + "/" + name;
            if (!IsRegularFile(installed_file))
            {
                if (error)
                    *error = "installed config missing: " + name;
                return false;
            }
            nlohmann::json installed_json;
            nlohmann::json target_json;
            std::string json_error;
            if (!ReadJsonFile(installed_file, &installed_json, &json_error))
            {
                if (error)
                    *error = json_error;
                return false;
            }
            if (!ReadJsonFile(target_file, &target_json, &json_error))
            {
                if (error)
                    *error = json_error;
                return false;
            }
            if (name == "server_config.json" &&
                installed_json.is_object() && target_json.is_object())
            {
                installed_json.erase("update-token");
                installed_json.erase("update-port");
                target_json.erase("update-token");
                target_json.erase("update-port");
            }
            if (installed_json != target_json)
            {
                if (error)
                    *error = "config changed in package: " + name;
                return false;
            }
        }

        const std::vector<std::string> installed_files = ListJsonFiles(installed_dir);
        for (const std::string &name : installed_files)
        {
            if (name == "array_config.json")
                continue;
            if (!IsRegularFile(target_dir + "/" + name))
            {
                if (error)
                    *error = "package config missing: " + name;
                return false;
            }
        }
        return true;
    }

    bool VerifyPackage(const std::string &root, const std::string &extracted, std::string *error)
    {
        VersionInfo target;
        std::string json_error;
        const std::string target_version_path = extracted + "/vuprs/version.json";
        if (!IsRegularFile(target_version_path))
        {
            if (error)
                *error = "package missing vuprs/version.json";
            return false;
        }
        if (!LoadVersionInfo(target_version_path, &target, true, &json_error))
        {
            if (error)
                *error = json_error;
            return false;
        }
        if (target.arch != "aarch64")
        {
            if (error)
                *error = "unsupported target arch: " + target.arch;
            return false;
        }

        VersionInfo current;
        current.version = "0.0.0";
        current.min_version = "0.0.0";
        current.arch = "aarch64";
        const std::string current_version_path = root + "/version.json";
        if (IsRegularFile(current_version_path))
        {
            if (!LoadVersionInfo(current_version_path, &current, false, &json_error))
            {
                if (error)
                    *error = json_error;
                return false;
            }
            if (current.min_version.empty())
                current.min_version = "0.0.0";
            if (current.arch.empty())
                current.arch = "aarch64";
        }
        if (current.kernel_vermagic.empty())
            current.kernel_vermagic = ReadVermagicFromKo(root + "/xdma.ko");

        if (!current.arch.empty() && target.arch != current.arch)
        {
            if (error)
                *error = "arch mismatch: installed " + current.arch + ", package " + target.arch;
            return false;
        }
        if (!current.kernel_vermagic.empty() && target.kernel_vermagic != current.kernel_vermagic)
        {
            if (error)
                *error = "kernel_vermagic mismatch: installed '" + current.kernel_vermagic +
                         "', package '" + target.kernel_vermagic + "'";
            return false;
        }

        Version target_ver, current_ver, min_ver;
        ParseVersion(target.version, &target_ver);
        ParseVersion(current.version, &current_ver);
        ParseVersion(current.min_version, &min_ver);
        if (CompareVersion(target_ver, current_ver) < 0 &&
            CompareVersion(target_ver, min_ver) < 0)
        {
            if (error)
                *error = "downgrade to " + target.version + " is below allowed min_version " + current.min_version;
            return false;
        }

        if (!CompareConfigs(root, extracted, error))
            return false;

        std::cout << "package verified: " << current.version << " -> " << target.version << "\n";
        return true;
    }

    std::string NowIso()
    {
        std::time_t now = std::time(nullptr);
        struct tm *tm_ptr = std::gmtime(&now);
        char buffer[32];
        if (tm_ptr == nullptr)
            return "";
        std::strftime(buffer, sizeof(buffer), "%Y-%m-%dT%H:%M:%SZ", tm_ptr);
        return buffer;
    }

    bool WriteState(const std::string &file,
                    const std::string &state,
                    const std::string &root,
                    const std::string &target_json,
                    const std::string &message,
                    std::string *error)
    {
        std::string from_version;
        std::string to_version;
        const std::string current_version_path = root + "/version.json";
        if (IsRegularFile(current_version_path))
        {
            nlohmann::json current_json;
            if (ReadJsonFile(current_version_path, &current_json, nullptr))
                from_version = GetStringField(current_json, "version");
        }
        if (!target_json.empty() && IsRegularFile(target_json))
        {
            nlohmann::json target;
            if (ReadJsonFile(target_json, &target, nullptr))
                to_version = GetStringField(target, "version");
        }

        nlohmann::json state_json;
        state_json["state"] = state;
        state_json["from_version"] = from_version;
        state_json["to_version"] = to_version;
        state_json["message"] = Trim(message);
        state_json["updated_at"] = NowIso();

        const std::string tmp = file + ".tmp";
        std::ofstream out(tmp, std::ios::trunc);
        if (!out.is_open())
        {
            if (error)
                *error = "cannot write state file: " + file;
            return false;
        }
        out << state_json.dump(4) << "\n";
        out.close();
        if (!out)
        {
            std::remove(tmp.c_str());
            if (error)
                *error = "failed to write state file: " + file;
            return false;
        }
        if (std::rename(tmp.c_str(), file.c_str()) != 0)
        {
            std::remove(tmp.c_str());
            if (error)
                *error = "failed to replace state file: " + file;
            return false;
        }
        return true;
    }
}

int main(int argc, char *argv[])
{
    if (argc < 2)
    {
        Usage(argv[0]);
        return 2;
    }
    const std::string command = argv[1];
    if (command == "-h" || command == "--help")
    {
        Usage(argv[0]);
        return 0;
    }

    std::string file;
    std::string expected_sha;
    std::string root;
    std::string extracted;
    std::string state;
    std::string target_json;
    std::string message;

    for (int i = 2; i < argc; i++)
    {
        const std::string arg = argv[i];
        const auto next = [&](std::string *value) -> bool
        {
            if (i + 1 >= argc)
                return false;
            *value = argv[++i];
            return true;
        };
        if (arg == "--file")
        {
            if (!next(&file))
                return 2;
        }
        else if (arg == "--sha256")
        {
            if (!next(&expected_sha))
                return 2;
        }
        else if (arg == "--root")
        {
            if (!next(&root))
                return 2;
        }
        else if (arg == "--extracted")
        {
            if (!next(&extracted))
                return 2;
        }
        else if (arg == "--state")
        {
            if (!next(&state))
                return 2;
        }
        else if (arg == "--target-json")
        {
            if (!next(&target_json))
                return 2;
        }
        else if (arg == "--message")
        {
            if (!next(&message))
                return 2;
        }
        else
        {
            std::cerr << "ERROR: unknown option: " << arg << "\n";
            return 2;
        }
    }

    if (command == "verify-sha256")
    {
        if (file.empty() || expected_sha.empty())
        {
            std::cerr << "ERROR: --file and --sha256 are required\n";
            return 2;
        }
        const std::string expected = ToLower(expected_sha);
        if (!IsSha256Hex(expected))
        {
            std::cerr << "ERROR: invalid SHA-256: " << expected_sha << "\n";
            return 1;
        }
        std::string actual;
        if (!vuprs::update::Sha256::HashFile(file, &actual))
        {
            std::cerr << "ERROR: cannot read file: " << file << "\n";
            return 1;
        }
        if (actual != expected)
        {
            std::cerr << "ERROR: SHA-256 mismatch: expected " << expected << ", got " << actual << "\n";
            return 1;
        }
        return 0;
    }

    if (command == "verify-package")
    {
        if (root.empty() || extracted.empty())
        {
            std::cerr << "ERROR: --root and --extracted are required\n";
            return 2;
        }
        std::string error;
        if (!VerifyPackage(root, extracted, &error))
        {
            std::cerr << "ERROR: " << error << "\n";
            return 1;
        }
        return 0;
    }

    if (command == "write-state")
    {
        if (file.empty() || state.empty() || root.empty())
        {
            std::cerr << "ERROR: --file, --state and --root are required\n";
            return 2;
        }
        std::string error;
        if (!WriteState(file, state, root, target_json, message, &error))
        {
            std::cerr << "ERROR: " << error << "\n";
            return 1;
        }
        return 0;
    }

    if (command == "get-port")
    {
        if (root.empty())
        {
            std::cerr << "ERROR: --root is required\n";
            return 2;
        }
        std::string port = "8080";
        const std::string config_path = root + "/configs/server_config.json";
        if (IsRegularFile(config_path))
        {
            nlohmann::json config;
            if (ReadJsonFile(config_path, &config, nullptr) && config.is_object() &&
                config.contains("port"))
            {
                if (config["port"].is_string())
                    port = config["port"].get<std::string>();
                else if (config["port"].is_number_integer())
                    port = std::to_string(config["port"].get<int>());
            }
        }
        std::cout << port << "\n";
        return 0;
    }

    std::cerr << "ERROR: unknown command: " << command << "\n";
    Usage(argv[0]);
    return 2;
}
