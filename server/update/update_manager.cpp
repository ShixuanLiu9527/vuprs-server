#include <algorithm>
#include <cctype>
#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <fstream>
#include <sstream>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>
#include <fcntl.h>
#include "server/update/update_manager.h"

namespace
{
    std::string Trim(const std::string &value)
    {
        const size_t begin = value.find_first_not_of(" \t\r\n");
        if (begin == std::string::npos)
            return "";
        const size_t end = value.find_last_not_of(" \t\r\n");
        return value.substr(begin, end - begin + 1);
    }

    std::string Sanitize(const std::string &value)
    {
        std::string out = Trim(value);
        for (char &c : out)
        {
            if (c == '\n' || c == '\r' || c == '\t' || c == '"' || c == '\\')
                c = ' ';
        }
        if (out.size() > 1000)
            out.resize(1000);
        return out;
    }

    std::string ToLower(std::string value)
    {
        std::transform(value.begin(), value.end(), value.begin(),
                       [](unsigned char c)
                       { return static_cast<char>(std::tolower(c)); });
        return value;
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

    std::string NowIso()
    {
        std::time_t now = std::time(nullptr);
        struct tm tm_value;
        gmtime_r(&now, &tm_value);
        char buffer[32];
        std::strftime(buffer, sizeof(buffer), "%Y-%m-%dT%H:%M:%SZ", &tm_value);
        return buffer;
    }

    std::string ShellQuote(const std::string &value)
    {
        std::string out = "'";
        for (char c : value)
        {
            if (c == '\'')
                out += "'\\''";
            else
                out += c;
        }
        out += "'";
        return out;
    }

    bool RunCapture(const std::string &command, std::string *output)
    {
        if (output != nullptr)
            output->clear();
        FILE *pipe = popen(command.c_str(), "r");
        if (pipe == nullptr)
            return false;
        char buffer[512];
        while (std::fgets(buffer, sizeof(buffer), pipe) != nullptr)
        {
            if (output != nullptr && output->size() < 8192)
                output->append(buffer);
        }
        const int status = pclose(pipe);
        if (status == -1)
            return false;
        if (!WIFEXITED(status))
            return false;
        return WEXITSTATUS(status) == 0;
    }

    bool EnsureDirectory(const std::string &path)
    {
        if (mkdir(path.c_str(), 0755) == 0)
            return true;
        if (errno != EEXIST)
            return false;
        struct stat st;
        return stat(path.c_str(), &st) == 0 && S_ISDIR(st.st_mode);
    }
}

beamedge::update::UpdateManager::UpdateManager(const std::string &root_dir,
                                            const std::string &token,
                                            uint16_t update_port,
                                            const std::string &current_version)
    : root_dir_(root_dir.empty() ? "." : root_dir),
      token_(token),
      update_port_(update_port),
      current_version_(current_version)
{
    while (this->root_dir_.size() > 1 && this->root_dir_.back() == '/')
        this->root_dir_.pop_back();
    this->state_.from_version = this->current_version_;
    this->state_.updated_at = NowIso();
    this->RefreshStateLocked();
}

beamedge::update::UpdateManager::~UpdateManager()
{
    std::lock_guard<std::mutex> lock(this->mut_);
    this->CloseUploadLocked(false);
}

std::string beamedge::update::UpdateManager::StagingDir() const
{
    return this->root_dir_ + "/.update";
}

std::string beamedge::update::UpdateManager::PackagePath() const
{
    return this->StagingDir() + "/package.tar.gz";
}

std::string beamedge::update::UpdateManager::MetaPath() const
{
    return this->StagingDir() + "/package.meta";
}

std::string beamedge::update::UpdateManager::StateFilePath() const
{
    return this->root_dir_ + "/update_state.json";
}

std::string beamedge::update::UpdateManager::UpdaterScriptPath() const
{
    return this->root_dir_ + "/scripts/update/apply_update.sh";
}

bool beamedge::update::UpdateManager::CheckToken(const std::string &token) const
{
    if (this->token_.empty())
        return false;
    return token == this->token_;
}

void beamedge::update::UpdateManager::RefreshStateLocked()
{
    std::ifstream file(this->StateFilePath());
    if (!file.is_open())
        return;
    nlohmann::json json_data;
    try
    {
        file >> json_data;
    }
    catch (...)
    {
        return;
    }
    if (!json_data.is_object())
        return;
    if (json_data.contains("state") && json_data["state"].is_string())
        this->state_.state = json_data["state"].get<std::string>();
    if (json_data.contains("from_version") && json_data["from_version"].is_string())
        this->state_.from_version = json_data["from_version"].get<std::string>();
    if (json_data.contains("to_version") && json_data["to_version"].is_string())
        this->state_.to_version = json_data["to_version"].get<std::string>();
    if (json_data.contains("message") && json_data["message"].is_string())
        this->state_.message = json_data["message"].get<std::string>();
    if (json_data.contains("updated_at") && json_data["updated_at"].is_string())
        this->state_.updated_at = json_data["updated_at"].get<std::string>();
    if (this->state_.from_version.empty())
        this->state_.from_version = this->current_version_;
    if (this->state_.state.empty())
        this->state_.state = "idle";
}

bool beamedge::update::UpdateManager::SaveStateLocked(const std::string &state,
                                                   const std::string &to_version,
                                                   const std::string &message)
{
    this->state_.state = state;
    this->state_.to_version = to_version;
    this->state_.message = Sanitize(message);
    this->state_.updated_at = NowIso();
    if (this->state_.from_version.empty())
        this->state_.from_version = this->current_version_;
    nlohmann::json json_data;
    json_data["state"] = this->state_.state;
    json_data["from_version"] = this->state_.from_version;
    json_data["to_version"] = this->state_.to_version;
    json_data["message"] = this->state_.message;
    json_data["updated_at"] = this->state_.updated_at;
    const std::string tmp = this->StateFilePath() + ".tmp";
    std::ofstream file(tmp, std::ios::trunc);
    if (!file.is_open())
        return false;
    file << json_data.dump(4) << "\n";
    file.close();
    if (!file)
        return false;
    if (std::rename(tmp.c_str(), this->StateFilePath().c_str()) != 0)
    {
        std::remove(tmp.c_str());
        return false;
    }
    return true;
}

void beamedge::update::UpdateManager::CloseUploadLocked(bool remove_files)
{
    if (this->upload_fd_ >= 0)
    {
        close(this->upload_fd_);
        this->upload_fd_ = -1;
    }
    this->upload_active_ = false;
    this->upload_expected_size_ = 0;
    this->upload_received_ = 0;
    this->upload_sha256_.clear();
    if (remove_files)
    {
        std::remove(this->PackagePath().c_str());
        std::remove(this->MetaPath().c_str());
    }
}

bool beamedge::update::UpdateManager::IsActive() const
{
    std::lock_guard<std::mutex> lock(this->mut_);
    const_cast<UpdateManager *>(this)->RefreshStateLocked();
    return this->state_.state == "prepared" ||
           this->state_.state == "receiving" ||
           this->state_.state == "verifying" ||
           this->state_.state == "applying";
}

bool beamedge::update::UpdateManager::IsApplying() const
{
    std::lock_guard<std::mutex> lock(this->mut_);
    const_cast<UpdateManager *>(this)->RefreshStateLocked();
    return this->state_.state == "applying";
}

bool beamedge::update::UpdateManager::IsUploading() const
{
    std::lock_guard<std::mutex> lock(this->mut_);
    const_cast<UpdateManager *>(this)->RefreshStateLocked();
    return this->state_.state == "receiving";
}

bool beamedge::update::UpdateManager::Prepare(const std::string &token,
                                            bool force,
                                            std::string *error)
{
    std::lock_guard<std::mutex> lock(this->mut_);
    if (!this->CheckToken(token))
    {
        if (error)
            *error = "unauthorized";
        return false;
    }
    this->RefreshStateLocked();
    if (this->state_.state == "applying")
    {
        if (error)
            *error = "update is already applying";
        return false;
    }
    this->CloseUploadLocked(true);
    this->state_.from_version = this->current_version_;
    if (!this->SaveStateLocked("prepared", "", "prepared"))
    {
        if (error)
            *error = "cannot write update state file";
        return false;
    }
    this->force_ = force;
    return true;
}

bool beamedge::update::UpdateManager::Cancel(const std::string &token, std::string *error)
{
    std::lock_guard<std::mutex> lock(this->mut_);
    if (!this->CheckToken(token))
    {
        if (error)
            *error = "unauthorized";
        return false;
    }
    this->RefreshStateLocked();
    if (this->state_.state == "applying")
    {
        if (error)
            *error = "update is already applying";
        return false;
    }
    this->CloseUploadLocked(true);
    if (!this->SaveStateLocked("idle", "", "cancelled"))
    {
        if (error)
            *error = "cannot write update state file";
        return false;
    }
    this->force_ = false;
    return true;
}

nlohmann::json beamedge::update::UpdateManager::StatusJson() const
{
    std::lock_guard<std::mutex> lock(this->mut_);
    const_cast<UpdateManager *>(this)->RefreshStateLocked();
    nlohmann::json json_data;
    json_data["state"] = this->state_.state;
    json_data["from_version"] = this->state_.from_version;
    json_data["to_version"] = this->state_.to_version;
    json_data["message"] = this->state_.message;
    json_data["updated_at"] = this->state_.updated_at;
    json_data["current_version"] = this->current_version_;
    return json_data;
}

bool beamedge::update::UpdateManager::BeginUpload(const std::string &token,
                                               uint64_t size,
                                               const std::string &sha256,
                                               uint64_t *resume_offset,
                                               uint64_t *chunk_size,
                                               std::string *error)
{
    std::lock_guard<std::mutex> lock(this->mut_);
    if (!this->CheckToken(token))
    {
        if (error)
            *error = "unauthorized";
        return false;
    }
    this->RefreshStateLocked();
    if (this->state_.state != "prepared" && this->state_.state != "receiving")
    {
        if (error)
            *error = "update_prepare must be called first";
        return false;
    }
    if (size == 0 || size > MAX_PACKAGE_SIZE)
    {
        if (error)
            *error = "invalid package size";
        return false;
    }
    const std::string sha_lower = ToLower(sha256);
    if (!IsSha256Hex(sha_lower))
    {
        if (error)
            *error = "invalid sha256";
        return false;
    }
    if (!EnsureDirectory(this->StagingDir()))
    {
        if (error)
            *error = "cannot create staging directory";
        return false;
    }

    this->CloseUploadLocked(false);

    std::string meta_sha;
    uint64_t meta_size = 0;
    {
        std::ifstream meta(this->MetaPath());
        if (meta.is_open())
            meta >> meta_sha >> meta_size;
    }
    struct stat st;
    const bool package_exists = stat(this->PackagePath().c_str(), &st) == 0 && S_ISREG(st.st_mode);
    uint64_t offset = 0;
    int fd = -1;
    if (this->state_.state == "receiving" &&
        meta_sha == sha_lower &&
        meta_size == size &&
        package_exists &&
        static_cast<uint64_t>(st.st_size) <= size)
    {
        offset = static_cast<uint64_t>(st.st_size);
        fd = open(this->PackagePath().c_str(), O_RDWR);
    }
    else
    {
        std::remove(this->PackagePath().c_str());
        std::remove(this->MetaPath().c_str());
        fd = open(this->PackagePath().c_str(), O_RDWR | O_CREAT | O_TRUNC, 0644);
        if (fd >= 0)
        {
            std::ofstream meta(this->MetaPath().c_str(), std::ios::trunc);
            if (meta.is_open())
                meta << sha_lower << " " << size << "\n";
        }
        offset = 0;
    }
    if (fd < 0)
    {
        if (error)
            *error = "cannot open staging package";
        return false;
    }

    this->upload_fd_ = fd;
    this->upload_active_ = true;
    this->upload_expected_size_ = size;
    this->upload_received_ = offset;
    this->upload_sha256_ = sha_lower;
    if (!this->SaveStateLocked("receiving", "", "receiving package"))
    {
        this->CloseUploadLocked(true);
        if (error)
            *error = "cannot write update state file";
        return false;
    }
    if (resume_offset)
        *resume_offset = offset;
    if (chunk_size)
        *chunk_size = CHUNK_SIZE;
    return true;
}

bool beamedge::update::UpdateManager::WriteChunk(uint64_t offset,
                                              const uint8_t *data,
                                              size_t length,
                                              uint64_t *received,
                                              std::string *error)
{
    std::lock_guard<std::mutex> lock(this->mut_);
    if (!this->upload_active_ || this->upload_fd_ < 0 || this->state_.state != "receiving")
    {
        if (error)
            *error = "no active upload";
        return false;
    }
    if (length == 0)
    {
        if (error)
            *error = "empty chunk";
        return false;
    }
    if (offset != this->upload_received_)
    {
        if (error)
            *error = "unexpected chunk offset";
        return false;
    }
    if (offset > this->upload_expected_size_ ||
        length > this->upload_expected_size_ - offset)
    {
        if (error)
            *error = "chunk exceeds package size";
        return false;
    }
    size_t written = 0;
    while (written < length)
    {
        const ssize_t n = pwrite(this->upload_fd_,
                                 data + written,
                                 length - written,
                                 static_cast<off_t>(offset + written));
        if (n < 0)
        {
            if (errno == EINTR)
                continue;
            if (error)
                *error = "write failed";
            return false;
        }
        if (n == 0)
        {
            if (error)
                *error = "short write";
            return false;
        }
        written += static_cast<size_t>(n);
    }
    this->upload_received_ += length;
    if (received)
        *received = this->upload_received_;
    return true;
}

bool beamedge::update::UpdateManager::VerifyPackageLocked(const std::string &sha256,
                                                       std::string *output,
                                                       std::string *error)
{
    const std::string force_arg = this->force_ ? " --force" : "";
    if (!RunCapture("cd " + ShellQuote(this->root_dir_) +
                        " && bash ./scripts/update/apply_update.sh --verify --package .update/package.tar.gz --sha256 " +
                        sha256 + force_arg + " 2>&1",
                    output))
    {
        if (error)
            *error = "package verification failed";
        return false;
    }
    return true;
}

bool beamedge::update::UpdateManager::LaunchApplyLocked(const std::string &sha256, std::string *error)
{
    const std::string force_arg = this->force_ ? " --force" : "";
    const std::string apply_command = "cd " + ShellQuote(this->root_dir_) +
                                      " && bash ./scripts/update/apply_update.sh --apply --package .update/package.tar.gz --sha256 " +
                                      sha256 + force_arg;
    const std::string working_directory = "\"$(cd " + ShellQuote(this->root_dir_) + " && pwd)\"";
    /* Under systemd, a process started from this service stays in the
     * beamedge-server cgroup even after setsid(), so systemctl stop would kill
     * the updater before it replaces the files. Launch it as a separate
     * transient unit instead; manual starts use setsid/nohup as before. */
    const std::string command =
        "if command -v systemctl >/dev/null 2>&1 && systemctl is-active --quiet beamedge-server 2>/dev/null; then "
        "if ! command -v systemd-run >/dev/null 2>&1; then "
        "echo 'systemd-run is required to update a systemd-managed server' >&2; exit 1; fi; "
        "systemd-run --quiet --collect --working-directory=" + working_directory +
        " /bin/bash -c " + ShellQuote(apply_command) +
        " || systemd-run --quiet --working-directory=" + working_directory +
        " /bin/bash -c " + ShellQuote(apply_command) + " || exit 1; "
        "elif command -v setsid >/dev/null 2>&1; then "
        "setsid /bin/bash -c " + ShellQuote(apply_command) + " >/dev/null 2>&1 < /dev/null & "
        "elif command -v nohup >/dev/null 2>&1; then "
        "nohup /bin/bash -c " + ShellQuote(apply_command) + " >/dev/null 2>&1 < /dev/null & "
        "else "
        "/bin/bash -c " + ShellQuote(apply_command) + " >/dev/null 2>&1 < /dev/null & "
        "fi";
    const int status = std::system(command.c_str());
    if (status == -1 || !WIFEXITED(status) || WEXITSTATUS(status) != 0)
    {
        if (error)
            *error = "failed to launch updater";
        return false;
    }
    return true;
}

bool beamedge::update::UpdateManager::FinishUpload(const std::string &token,
                                                std::string *error,
                                                std::string *info)
{
    std::lock_guard<std::mutex> lock(this->mut_);
    if (!this->CheckToken(token))
    {
        if (error)
            *error = "unauthorized";
        return false;
    }
    if (!this->upload_active_ || this->state_.state != "receiving")
    {
        if (error)
            *error = "no active upload";
        return false;
    }
    if (this->upload_fd_ >= 0)
    {
        close(this->upload_fd_);
        this->upload_fd_ = -1;
    }
    this->upload_active_ = false;
    if (this->upload_received_ != this->upload_expected_size_)
    {
        const std::string message = "received size does not match announced size";
        this->SaveStateLocked("failed", "", message);
        if (error)
            *error = message;
        return false;
    }

    this->SaveStateLocked("verifying", "", "verifying package");
    std::string output;
    std::string verify_error;
    if (!this->VerifyPackageLocked(this->upload_sha256_, &output, &verify_error))
    {
        std::string message = output.empty() ? verify_error : output;
        message = Sanitize(message);
        if (message.empty())
            message = "package verification failed";
        this->SaveStateLocked("failed", "", message);
        if (error)
            *error = message;
        return false;
    }

    if (!this->SaveStateLocked("applying", "", "applying update"))
    {
        if (error)
            *error = "cannot write update state file";
        return false;
    }
    std::string launch_error;
    if (!this->LaunchApplyLocked(this->upload_sha256_, &launch_error))
    {
        this->SaveStateLocked("failed", "", launch_error);
        if (error)
            *error = launch_error;
        return false;
    }
    if (info)
        *info = output.empty() ? "verification passed; update starting" : Sanitize(output);
    return true;
}

void beamedge::update::UpdateManager::AbortUpload()
{
    std::lock_guard<std::mutex> lock(this->mut_);
    this->CloseUploadLocked(true);
}
