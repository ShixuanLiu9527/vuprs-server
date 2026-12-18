#ifndef BEAMEDGE_SERVER_UPDATE_MANAGER_H
#define BEAMEDGE_SERVER_UPDATE_MANAGER_H

#include <cstddef>
#include <cstdint>
#include <mutex>
#include <string>
#include "3rdparty/nlohmann/json.hpp"

namespace beamedge
{
    namespace update
    {
        /**
         * @brief State machine, staging storage and verification launcher for
         *        server updates.
         *
         * Kept separate from ServerCore so the update TCP server and the
         * control commands share the same state.
         */
        class UpdateManager
        {
        public:
            UpdateManager(const std::string &root_dir,
                          const std::string &token,
                          uint16_t update_port,
                          const std::string &current_version);
            ~UpdateManager();

            UpdateManager(const UpdateManager &) = delete;
            UpdateManager &operator=(const UpdateManager &) = delete;

            static constexpr uint64_t CHUNK_SIZE = 1024ULL * 1024ULL;
            static constexpr uint64_t MAX_PACKAGE_SIZE = 64ULL * 1024ULL * 1024ULL;

            bool HasToken() const { return !this->token_.empty(); }
            bool CheckToken(const std::string &token) const;
            uint16_t UpdatePort() const { return this->update_port_; }
            const std::string &CurrentVersion() const { return this->current_version_; }

            bool IsActive() const;
            bool IsApplying() const;
            bool IsUploading() const;

            bool Prepare(const std::string &token, bool force, std::string *error);
            bool Cancel(const std::string &token, std::string *error);
            nlohmann::json StatusJson() const;

            bool BeginUpload(const std::string &token,
                             uint64_t size,
                             const std::string &sha256,
                             uint64_t *resume_offset,
                             uint64_t *chunk_size,
                             std::string *error);
            bool WriteChunk(uint64_t offset,
                            const uint8_t *data,
                            size_t length,
                            uint64_t *received,
                            std::string *error);
            bool FinishUpload(const std::string &token,
                              std::string *error,
                              std::string *info);
            void AbortUpload();

        private:
            struct State
            {
                std::string state = "idle";
                std::string from_version;
                std::string to_version;
                std::string message;
                std::string updated_at;
            };

            std::string StagingDir() const;
            std::string PackagePath() const;
            std::string MetaPath() const;
            std::string StateFilePath() const;
            std::string UpdaterScriptPath() const;

            void RefreshStateLocked();
            bool SaveStateLocked(const std::string &state,
                                 const std::string &to_version,
                                 const std::string &message);
            void CloseUploadLocked(bool remove_files);

            bool VerifyPackageLocked(const std::string &sha256,
                                     std::string *output,
                                     std::string *error);
            bool LaunchApplyLocked(const std::string &sha256, std::string *error);

            mutable std::mutex mut_;
            std::string root_dir_;
            std::string token_;
            uint16_t update_port_;
            std::string current_version_;
            State state_;

            int upload_fd_ = -1;
            bool upload_active_ = false;
            bool force_ = false;
            uint64_t upload_expected_size_ = 0;
            uint64_t upload_received_ = 0;
            std::string upload_sha256_;
        };
    }
}

#endif
