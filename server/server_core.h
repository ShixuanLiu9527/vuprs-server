#ifndef BEAMEDGE_SERVER_CORE_H
#define BEAMEDGE_SERVER_CORE_H

#include <atomic>
#include <cstdint>
#include <cstdio>
#include <memory>
#include <mutex>
#include <string>
#include "hybrid/hybrid_bf.h"
#include "server/net/control_worker.h"
#include "server/net/frame_publisher.h"
#include "server/update/update_manager.h"
#include "3rdparty/nlohmann/json.hpp"

namespace spdlog
{
    class logger;
}

namespace beamedge
{
    struct SystemLoggerConfig
    {
        std::string hybrid_logger_dir;
        std::string server_logger_dir;
        std::string inference_logger_dir;
        SystemLoggerConfig() = default;
        bool InitFromJson(const std::string &filename);
    };

    struct SystemConfigFiles
    {
        std::string server_config_json;
        std::string fpga_config_json;
        std::string bf_array_config_json;
        std::string fir_config_json;
        std::string inference_model_config_json;
        std::string hybrid_default_config_json;
        SystemLoggerConfig logger_configs;
    };

    struct ServerConfig
    {
        uint16_t port = 8080;
        size_t max_payload_bytes = 8UL * 1024UL * 1024UL;
        size_t data_queue_frames = 64;
        size_t control_queue_frames = 16;
        uint16_t update_port = 8081;
        std::string update_token;
    };

    /**
     * @brief Algorithm/control core. Network transport is server/net/AsioServer.
     *
     * Commands are executed by ControlWorker; data is delivered through callbacks
     * to FramePublisher.
     */
    class ServerCore : public net::IControlService
    {
    public:
        ServerCore();
        ~ServerCore();

        ServerCore(const ServerCore &) = delete;
        ServerCore &operator=(const ServerCore &) = delete;

        void InitSystemConfigFiles(const SystemConfigFiles &config);
        bool ConfigDone() const { return this->config_done_; }
        bool RunHardwareSelfTest(std::string *error);
        std::shared_ptr<spdlog::logger> Logger() const { return this->server_logger_; }
        bool Run();
        void Stop();
        uint16_t Port() const { return this->server_config_.port; }
        size_t MaxPayloadBytes() const { return this->server_config_.max_payload_bytes; }
        size_t DataQueueFrames() const { return this->server_config_.data_queue_frames; }
        size_t ControlQueueFrames() const { return this->server_config_.control_queue_frames; }
        uint16_t UpdatePort() const { return this->server_config_.update_port; }
        std::string UpdateToken() const { return this->server_config_.update_token; }
        std::shared_ptr<update::UpdateManager> UpdateManagerPtr() const { return this->update_manager_; }
        const std::string &ServerVersion() const { return this->server_version_; }

        void SetPublisher(const std::shared_ptr<net::FramePublisher> &publisher);

        net::ControlResult Execute(const std::string &cmd, const nlohmann::json &params) override;
        bool HandleBinaryData(uint16_t type,
                              const uint8_t *data,
                              size_t length,
                              std::string *error) override;

    private:
        bool LoadServerConfigFromJson(const std::string &filename);
        void UpdateDmaBufferConfig(HybridBeamformerConfig *config);
        bool CheckUpdateToken(const nlohmann::json &params);
        bool LoadServerVersion();
        bool LoadModelPath();
        net::ControlResult GetArrayConfig();
        net::ControlResult SetArrayConfig(const nlohmann::json &params);
        net::ControlResult SetFirConfig(const nlohmann::json &params);
        net::ControlResult ModelUpdateBegin(const nlohmann::json &params);
        net::ControlResult ModelUpdateEnd(const nlohmann::json &params);
        net::ControlResult ModelUpdateAbort(const nlohmann::json &params);
        void CloseModelUpload(bool remove_temp);
        void OnBfResult(BeamformerResultMeta &&meta);
        void OnScanResult(ScanResult &&result);
        void OnInferenceResult(InferenceResultMeta &&meta);
        void UpdateBeamformerState(const std::string &name, int no_bf_channel);

        bool config_done_ = false;
        std::shared_ptr<spdlog::logger> server_logger_;
        std::shared_ptr<net::FramePublisher> publisher_;

        std::mutex mut_bf_;
        HybridBeamformer beamformer_;

        std::mutex mut_bf_config_;
        HybridBeamformerConfig bf_config_;

        std::mutex mut_scan_config_;
        ScanningConfig scan_config_;

        std::mutex mut_server_config_;
        ServerConfig server_config_;

        std::mutex mut_status_;
        std::string beamformer_name_ = "dcrcb";
        int no_bf_channel_ = 0;

        std::shared_ptr<update::UpdateManager> update_manager_;
        std::string server_version_ = "unknown";
        std::string array_config_path_;
        std::string fir_config_path_;
        std::string inference_config_path_;
        std::string model_path_;

        std::mutex mut_model_;
        bool model_upload_active_ = false;
        FILE *model_upload_file_ = nullptr;
        uint64_t model_upload_expected_size_ = 0;
        uint64_t model_upload_received_ = 0;
        std::string model_upload_sha256_;
        std::string model_upload_temp_path_;

        std::atomic<bool> resume_beamformer_on_cancel_{false};
        std::atomic<uint64_t> bf_sequence_{0};
        std::atomic<uint64_t> scan_sequence_{0};
        std::atomic<uint64_t> inference_sequence_{0};
    };
}

#endif
