#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <utility>
#include "config.h"
#include "algo/bf/bf_algo.h"
#include "algo/bf/bf_array.h"
#include "algo/bf/fir.h"
#include "algo/bf/scan_taper.h"
#include "fpga/fpga_data_conversion.h"
#include "logger/check.h"
#include "logger/log_manager.h"
#include "misc/string_parse.h"
#include "server/net/frame.h"
#include "server/update/sha256.h"
#include "server/server_core.h"

#define SERVER_LOG(level) _LOG(this->server_logger_ ? this->server_logger_ : spdlog::default_logger(), level)

namespace
{
    bool GetDouble(const nlohmann::json &params, const char *key, double *value)
    {
        if (!params.contains(key) || !params[key].is_string())
            return false;
        try
        {
            *value = std::stod(params[key].get<std::string>());
        }
        catch (...)
        {
            return false;
        }
        return std::isfinite(*value);
    }

    bool GetInt(const nlohmann::json &params, const char *key, int *value)
    {
        if (!params.contains(key) || !params[key].is_string())
            return false;
        try
        {
            *value = std::stoi(params[key].get<std::string>());
        }
        catch (...)
        {
            return false;
        }
        return true;
    }

    bool GetU64(const nlohmann::json &params, const char *key, uint64_t *value)
    {
        if (!params.contains(key))
            return false;
        if (params[key].is_string())
        {
            const std::string text = params[key].get<std::string>();
            if (text.empty() ||
                !std::all_of(text.begin(), text.end(),
                             [](unsigned char c)
                             { return std::isdigit(c) != 0; }))
                return false;
            try
            {
                size_t parsed = 0;
                const uint64_t number = std::stoull(text, &parsed);
                if (parsed != text.size())
                    return false;
                *value = number;
                return true;
            }
            catch (...)
            {
                return false;
            }
        }
        if (params[key].is_number_unsigned() || params[key].is_number_integer())
        {
            *value = params[key].get<uint64_t>();
            return true;
        }
        return false;
    }

    bool ParseNoBfChannel(const nlohmann::json &value, int *channel_index)
    {
        if (channel_index == nullptr)
            return false;
        if (value.is_string())
        {
            const std::string text = value.get<std::string>();
            const int named_index = beamedge::FindValueInVec(beamedge::ADC_CHANNEL_ADDR_MAP, text);
            if (named_index >= 0)
            {
                *channel_index = named_index;
                return true;
            }
            if (text.empty() ||
                !std::all_of(text.begin(), text.end(),
                             [](unsigned char c) { return std::isdigit(c) != 0; }))
                return false;
            try
            {
                size_t parsed = 0;
                const unsigned long index = std::stoul(text, &parsed);
                if (parsed != text.size() || index >= ADC_CHANNEL_NUMBER)
                    return false;
                *channel_index = static_cast<int>(index);
                return true;
            }
            catch (...)
            {
                return false;
            }
        }
        if (value.is_number_unsigned())
        {
            const uint64_t index = value.get<uint64_t>();
            if (index >= ADC_CHANNEL_NUMBER)
                return false;
            *channel_index = static_cast<int>(index);
            return true;
        }
        if (value.is_number_integer())
        {
            const int64_t index = value.get<int64_t>();
            if (index < 0 || index >= static_cast<int64_t>(ADC_CHANNEL_NUMBER))
                return false;
            *channel_index = static_cast<int>(index);
            return true;
        }
        return false;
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

    std::string ToLower(std::string value)
    {
        std::transform(value.begin(), value.end(), value.begin(),
                       [](unsigned char c)
                       { return static_cast<char>(std::tolower(c)); });
        return value;
    }

    bool ParseAlgorithmParams(const nlohmann::json &params,
                              beamedge::HybridBeamformerConfig *config,
                              std::string *error)
    {
        if (!params.is_object())
        {
            *error = "params must be an object";
            return false;
        }
        if (params.contains("fs") && (!GetDouble(params, "fs", &config->fs) || config->fs <= 0.0))
        {
            *error = "invalid fs";
            return false;
        }
        if (params.contains("wave_velocity") &&
            (!GetDouble(params, "wave_velocity", &config->bf_wave_velocity) || config->bf_wave_velocity <= 0.0))
        {
            *error = "invalid wave_velocity";
            return false;
        }
        if (params.contains("lower_frequency") && !GetDouble(params, "lower_frequency", &config->bf_freq__lo))
        {
            *error = "invalid lower_frequency";
            return false;
        }
        if (params.contains("upper_frequency") && !GetDouble(params, "upper_frequency", &config->bf_freq__hi))
        {
            *error = "invalid upper_frequency";
            return false;
        }
        if (params.contains("snapshot_window_size") &&
            (!GetDouble(params, "snapshot_window_size", &config->bf_cov_snapshots_window_size) ||
             config->bf_cov_snapshots_window_size < MIN_COVARIANCE_SNAPSHOT_WINDOW))
        {
            *error = "invalid snapshot_window_size";
            return false;
        }
        if (params.contains("covariance_average_index") &&
            (!GetDouble(params, "covariance_average_index", &config->bf_cov_freq_average_index) ||
             config->bf_cov_freq_average_index < 0.0 || config->bf_cov_freq_average_index >= 1.0))
        {
            *error = "invalid covariance_average_index";
            return false;
        }
        return true;
    }

    beamedge::net::ControlResult Error(beamedge::net::ControlError code, const std::string &info)
    {
        beamedge::net::ControlResult result;
        result.ok = false;
        result.error = static_cast<int>(code);
        result.info = info;
        return result;
    }

    beamedge::net::ControlResult Ok()
    {
        beamedge::net::ControlResult result;
        result.ok = true;
        result.error = static_cast<int>(beamedge::net::ControlError::OK);
        return result;
    }
}

bool beamedge::SystemLoggerConfig::InitFromJson(const std::string &filename)
{
    std::ifstream f;
    f.open(filename);
    RUNTIME_CHECK(f.is_open(), "system", "Cannot open file: " + filename);
    nlohmann::json json_data;
    try
    {
        f >> json_data;
    }
    catch (const std::exception &e)
    {
        RUNTIME_CHECK(false, "system", " " + std::string(e.what()));
    }
    RUNTIME_CHECK(json_data.contains("hybrid-logger-dir"), "system", "Missing key: hybrid-logger-dir");
    RUNTIME_CHECK(json_data.contains("server-logger-dir"), "system", "Missing key: server-logger-dir");
    RUNTIME_CHECK(json_data.contains("inference-logger-dir"), "system", "Missing key: inference-logger-dir");
    this->hybrid_logger_dir = json_data["hybrid-logger-dir"].get<std::string>();
    this->server_logger_dir = json_data["server-logger-dir"].get<std::string>();
    this->inference_logger_dir = json_data["inference-logger-dir"].get<std::string>();
    return true;
}

beamedge::ServerCore::ServerCore() = default;

beamedge::ServerCore::~ServerCore()
{
    this->Stop();
    this->CloseModelUpload(true);
}

void beamedge::ServerCore::UpdateDmaBufferConfig(beamedge::HybridBeamformerConfig *config)
{
    if (config == nullptr)
        return;
    config->UpdateDmaBufferParameters();
    const uint32_t max_descriptor_count = this->beamformer_.MaxDmaBufferCount(config->dma__buffer_points);
    if (max_descriptor_count > 0)
        config->UpdateDmaBufferParameters(max_descriptor_count);
}

bool beamedge::ServerCore::LoadServerConfigFromJson(const std::string &filename)
{
    std::ifstream f;
    f.open(filename);
    RUNTIME_CHECK(f.is_open(), "server", " Cannot open file: " + filename);
    nlohmann::json json_data;
    try
    {
        f >> json_data;
    }
    catch (const std::exception &e)
    {
        RUNTIME_CHECK(false, "server", " Error: " + std::string(e.what()));
    }
    uint16_t port = 8080;
    if (json_data.contains("port"))
        beamedge::__JsonStringParseINT<uint16_t>(&port, json_data, "port", true);
    else if (json_data.contains("initialize-port"))
        beamedge::__JsonStringParseINT<uint16_t>(&port, json_data, "initialize-port", true);
    RUNTIME_CHECK(port > 0, "server", " invalid port.");
    this->server_config_.port = port;

    uint32_t max_payload = static_cast<uint32_t>(this->server_config_.max_payload_bytes);
    uint32_t data_queue = static_cast<uint32_t>(this->server_config_.data_queue_frames);
    uint32_t control_queue = static_cast<uint32_t>(this->server_config_.control_queue_frames);
    if (json_data.contains("max-payload-bytes"))
        beamedge::__JsonStringParseINT<uint32_t>(&max_payload, json_data, "max-payload-bytes", true);
    if (json_data.contains("data-queue-frames"))
        beamedge::__JsonStringParseINT<uint32_t>(&data_queue, json_data, "data-queue-frames", true);
    if (json_data.contains("control-queue-frames"))
        beamedge::__JsonStringParseINT<uint32_t>(&control_queue, json_data, "control-queue-frames", true);
    RUNTIME_CHECK(max_payload > 0 && data_queue > 0 && control_queue > 0,
                  "server", " invalid queue/payload limits.");
    this->server_config_.max_payload_bytes = max_payload;
    this->server_config_.data_queue_frames = data_queue;
    this->server_config_.control_queue_frames = control_queue;

    uint16_t update_port = this->server_config_.update_port;
    if (json_data.contains("update-port"))
        beamedge::__JsonStringParseINT<uint16_t>(&update_port, json_data, "update-port", true);
    RUNTIME_CHECK(update_port > 0, "server", " invalid update-port.");
    this->server_config_.update_port = update_port;
    if (json_data.contains("update-token") && json_data["update-token"].is_string())
        this->server_config_.update_token = json_data["update-token"].get<std::string>();
    return true;
}

bool beamedge::ServerCore::LoadServerVersion()
{
    this->server_version_ = "unknown";
    std::ifstream file("./version.json");
    if (!file.is_open())
        return false;
    nlohmann::json json_data;
    try
    {
        file >> json_data;
    }
    catch (...)
    {
        return false;
    }
    if (json_data.contains("version") && json_data["version"].is_string())
        this->server_version_ = json_data["version"].get<std::string>();
    return this->server_version_ != "unknown";
}

bool beamedge::ServerCore::LoadModelPath()
{
    this->model_path_.clear();
    if (this->inference_config_path_.empty())
        return false;
    std::ifstream file(this->inference_config_path_);
    if (!file.is_open())
        return false;
    nlohmann::json json_data;
    try
    {
        file >> json_data;
    }
    catch (...)
    {
        return false;
    }
    if (json_data.contains("rknn-model") && json_data["rknn-model"].is_object() &&
        json_data["rknn-model"].contains("path") && json_data["rknn-model"]["path"].is_string())
        this->model_path_ = json_data["rknn-model"]["path"].get<std::string>();
    return !this->model_path_.empty();
}

bool beamedge::ServerCore::CheckUpdateToken(const nlohmann::json &params)
{
    if (!params.contains("token") || !params["token"].is_string())
        return false;
    const std::string token = params["token"].get<std::string>();
    std::lock_guard<std::mutex> lock(this->mut_server_config_);
    return !this->server_config_.update_token.empty() && token == this->server_config_.update_token;
}

beamedge::net::ControlResult beamedge::ServerCore::GetArrayConfig()
{
    if (this->array_config_path_.empty())
        return Error(net::ControlError::NOT_READY, "array config path missing");
    std::ifstream file(this->array_config_path_);
    if (!file.is_open())
        return Error(net::ControlError::NOT_READY, "cannot open array config");
    nlohmann::json json_data;
    try
    {
        file >> json_data;
    }
    catch (...)
    {
        return Error(net::ControlError::INTERNAL, "invalid array config json");
    }
    auto result = Ok();
    result.params["array_config"] = json_data;
    return result;
}

beamedge::net::ControlResult beamedge::ServerCore::SetArrayConfig(const nlohmann::json &params)
{
    if (this->array_config_path_.empty())
        return Error(net::ControlError::NOT_READY, "array config path missing");
    if (!params.contains("array_config") || !params["array_config"].is_object())
        return Error(net::ControlError::INVALID_PARAMS, "missing array_config object");
    const nlohmann::json array_config = params["array_config"];
    const std::string temp_path = this->array_config_path_ + ".tmp";
    {
        std::ofstream file(temp_path, std::ios::trunc);
        if (!file.is_open())
            return Error(net::ControlError::INTERNAL, "cannot write array config temp file");
        file << array_config.dump(4) << "\n";
        file.close();
        if (!file)
        {
            std::remove(temp_path.c_str());
            return Error(net::ControlError::INTERNAL, "failed to write array config temp file");
        }
    }
    try
    {
        beamedge::BeamFormingArray validator;
        if (!validator.LoadArrayFromJson(temp_path))
        {
            std::remove(temp_path.c_str());
            return Error(net::ControlError::INVALID_PARAMS, "invalid array config");
        }
    }
    catch (const std::exception &e)
    {
        std::remove(temp_path.c_str());
        return Error(net::ControlError::INVALID_PARAMS, std::string("invalid array config: ") + e.what());
    }
    if (std::rename(temp_path.c_str(), this->array_config_path_.c_str()) != 0)
    {
        std::remove(temp_path.c_str());
        return Error(net::ControlError::INTERNAL, "failed to replace array config");
    }
    auto result = Ok();
    result.params["effective"] = "next_start";
    return result;
}

beamedge::net::ControlResult beamedge::ServerCore::SetFirConfig(const nlohmann::json &params)
{
    if (this->fir_config_path_.empty())
        return Error(net::ControlError::NOT_READY, "fir config path missing");
    const nlohmann::json *request = &params;
    if (params.contains("fir_config"))
    {
        if (!params["fir_config"].is_object())
            return Error(net::ControlError::INVALID_PARAMS, "fir_config must be an object");
        request = &params["fir_config"];
    }
    uint64_t length = 0;
    if (!GetU64(*request, "length", &length))
        return Error(net::ControlError::INVALID_PARAMS, "invalid or missing length");
    if (length > 0xFFFFFFFFULL)
        return Error(net::ControlError::INVALID_PARAMS, "invalid fir length");

    nlohmann::json config;
    {
        std::ifstream file(this->fir_config_path_);
        if (!file.is_open())
            return Error(net::ControlError::NOT_READY, "cannot open fir config");
        try
        {
            file >> config;
        }
        catch (...)
        {
            return Error(net::ControlError::INTERNAL, "invalid fir config json");
        }
    }
    if (!config.is_object())
        return Error(net::ControlError::INTERNAL, "invalid fir config");
    uint32_t minimum_length = 0;
    uint32_t maximum_length = 0;
    {
        std::lock_guard<std::mutex> lock(this->mut_bf_); /* LOCK */
        minimum_length = this->beamformer_.FIRMinimumLength();
        maximum_length = this->beamformer_.FIRMaximumLength();
    }
    if (!beamedge::FIRCalculator::IsValidLength(static_cast<uint32_t>(length),
                                             minimum_length,
                                             maximum_length))
        return Error(net::ControlError::INVALID_PARAMS,
                     "invalid fir length: must be a power of two within [minimum-length, FIR_MAX_LEN]");

    config["length"] = std::to_string(length);
    config.erase("maximum-length");
    const std::string temp_path = this->fir_config_path_ + ".tmp";
    {
        std::ofstream file(temp_path, std::ios::trunc);
        if (!file.is_open())
            return Error(net::ControlError::INTERNAL, "cannot write fir config temp file");
        file << config.dump(4) << "\n";
        file.close();
        if (!file)
        {
            std::remove(temp_path.c_str());
            return Error(net::ControlError::INTERNAL, "failed to write fir config temp file");
        }
    }
    if (std::rename(temp_path.c_str(), this->fir_config_path_.c_str()) != 0)
    {
        std::remove(temp_path.c_str());
        return Error(net::ControlError::INTERNAL, "failed to replace fir config");
    }
    auto result = Ok();
    result.params["length"] = std::to_string(length);
    result.params["effective"] = "next_start";
    return result;
}

void beamedge::ServerCore::CloseModelUpload(bool remove_temp)
{
    if (this->model_upload_file_ != nullptr)
    {
        std::fclose(this->model_upload_file_);
        this->model_upload_file_ = nullptr;
    }
    if (remove_temp && !this->model_upload_temp_path_.empty())
        std::remove(this->model_upload_temp_path_.c_str());
    this->model_upload_active_ = false;
    this->model_upload_expected_size_ = 0;
    this->model_upload_received_ = 0;
    this->model_upload_sha256_.clear();
    this->model_upload_temp_path_.clear();
}

beamedge::net::ControlResult beamedge::ServerCore::ModelUpdateBegin(const nlohmann::json &params)
{
    if (!this->CheckUpdateToken(params))
        return Error(net::ControlError::UNAUTHORIZED, "invalid update token");
    uint64_t size = 0;
    if (!GetU64(params, "size", &size) || size == 0)
        return Error(net::ControlError::INVALID_PARAMS, "invalid model size");
    if (!params.contains("sha256") || !params["sha256"].is_string())
        return Error(net::ControlError::INVALID_PARAMS, "missing sha256");
    const std::string sha256 = ToLower(params["sha256"].get<std::string>());
    if (!IsSha256Hex(sha256))
        return Error(net::ControlError::INVALID_PARAMS, "invalid sha256");
    if (size > 256ULL * 1024ULL * 1024ULL)
        return Error(net::ControlError::INVALID_PARAMS, "model too large");
    if (this->update_manager_ && this->update_manager_->IsActive())
        return Error(net::ControlError::UPDATING, "server update in progress");
    if (this->model_path_.empty())
        this->LoadModelPath();
    if (this->model_path_.empty())
        return Error(net::ControlError::NOT_READY, "model path is not configured");

    std::lock_guard<std::mutex> lock(this->mut_model_);
    if (this->model_upload_active_)
        return Error(net::ControlError::BUSY, "model update already in progress");
    const std::string temp_path = this->model_path_ + ".tmp";
    FILE *file = std::fopen(temp_path.c_str(), "wb");
    if (file == nullptr)
        return Error(net::ControlError::INTERNAL, "cannot open model temp file: " + temp_path);
    this->model_upload_file_ = file;
    this->model_upload_active_ = true;
    this->model_upload_expected_size_ = size;
    this->model_upload_received_ = 0;
    this->model_upload_sha256_ = sha256;
    this->model_upload_temp_path_ = temp_path;
    auto result = Ok();
    result.params["restart_required"] = "1";
    return result;
}

beamedge::net::ControlResult beamedge::ServerCore::ModelUpdateEnd(const nlohmann::json &params)
{
    if (!this->CheckUpdateToken(params))
        return Error(net::ControlError::UNAUTHORIZED, "invalid update token");
    std::lock_guard<std::mutex> lock(this->mut_model_);
    if (!this->model_upload_active_ || this->model_upload_file_ == nullptr)
        return Error(net::ControlError::NOT_READY, "no active model upload");
    std::fclose(this->model_upload_file_);
    this->model_upload_file_ = nullptr;
    if (this->model_upload_received_ != this->model_upload_expected_size_)
    {
        this->CloseModelUpload(true);
        return Error(net::ControlError::INVALID_PARAMS, "model size mismatch");
    }
    std::string actual_sha;
    if (!update::Sha256::HashFile(this->model_upload_temp_path_, &actual_sha) ||
        actual_sha != this->model_upload_sha256_)
    {
        this->CloseModelUpload(true);
        return Error(net::ControlError::INVALID_PARAMS, "model sha256 mismatch");
    }
    const std::string target_path = this->model_path_;
    if (std::rename(this->model_upload_temp_path_.c_str(), target_path.c_str()) != 0)
    {
        this->CloseModelUpload(true);
        return Error(net::ControlError::INTERNAL, "failed to replace model file");
    }
    this->model_upload_active_ = false;
    this->model_upload_expected_size_ = 0;
    this->model_upload_received_ = 0;
    this->model_upload_sha256_.clear();
    this->model_upload_temp_path_.clear();
    auto result = Ok();
    result.params["model_path"] = target_path;
    result.params["restart_required"] = "1";
    return result;
}

beamedge::net::ControlResult beamedge::ServerCore::ModelUpdateAbort(const nlohmann::json &params)
{
    if (!this->CheckUpdateToken(params))
        return Error(net::ControlError::UNAUTHORIZED, "invalid update token");
    std::lock_guard<std::mutex> lock(this->mut_model_);
    this->CloseModelUpload(true);
    return Ok();
}

bool beamedge::ServerCore::HandleBinaryData(uint16_t type,
                                          const uint8_t *data,
                                          size_t length,
                                          std::string *error)
{
    if (type != static_cast<uint16_t>(net::MessageType::MODEL_DATA))
    {
        if (error)
            *error = "unsupported binary data type";
        return false;
    }
    std::lock_guard<std::mutex> lock(this->mut_model_);
    if (!this->model_upload_active_ || this->model_upload_file_ == nullptr)
    {
        if (error)
            *error = "no active model upload";
        return false;
    }
    if (length > 0 &&
        (this->model_upload_received_ > this->model_upload_expected_size_ ||
         length > this->model_upload_expected_size_ - this->model_upload_received_))
    {
        if (error)
            *error = "model size exceeded";
        return false;
    }
    if (length > 0 && std::fwrite(data, 1, length, this->model_upload_file_) != length)
    {
        if (error)
            *error = "failed to write model chunk";
        return false;
    }
    this->model_upload_received_ += length;
    return true;
}

void beamedge::ServerCore::InitSystemConfigFiles(const beamedge::SystemConfigFiles &config)
{
    bool config_result = true;
    try
    {
        this->server_logger_ = beamedge::LogManager::getLogger("server", "log.txt", config.logger_configs.server_logger_dir);
        config_result &= this->LoadServerConfigFromJson(config.server_config_json);
        this->array_config_path_ = config.bf_array_config_json;
        this->fir_config_path_ = config.fir_config_json;
        this->inference_config_path_ = config.inference_model_config_json;
        this->LoadServerVersion();
        this->LoadModelPath();
        this->update_manager_ = std::make_shared<update::UpdateManager>(
            ".", this->server_config_.update_token, this->server_config_.update_port, this->server_version_);
        {
            std::lock_guard<std::mutex> lock(this->mut_bf_); /* LOCK */
            config_result &= this->beamformer_.InitHybridBeamformer(config.fpga_config_json,
                                                                    config.bf_array_config_json,
                                                                    config.fir_config_json,
                                                                    config.logger_configs.hybrid_logger_dir);
            try
            {
                if (!this->beamformer_.InitInference(config.inference_model_config_json,
                                                     config.logger_configs.inference_logger_dir))
                {
                    SERVER_LOG(V_WARN) << "[server] inference unavailable, continuing without fault detection.";
                }
            }
            catch (const std::exception &e)
            {
                SERVER_LOG(V_ERROR) << "[server] inference init failed: " << e.what()
                                    << ", continuing without fault detection.";
            }
        }
        {
            std::lock_guard<std::mutex> lock(this->mut_bf_config_); /* LOCK */
            config_result &= this->bf_config_.FromJson(config.hybrid_default_config_json);
            this->UpdateDmaBufferConfig(&this->bf_config_);
        }
        RUNTIME_CHECK(config_result, "server", "Config error.");
        this->beamformer_.SetResultCallback([this](BeamformerResultMeta &&meta)
                                            { this->OnBfResult(std::move(meta)); });
        this->beamformer_.SetScanCallback([this](ScanResult &&result)
                                          { this->OnScanResult(std::move(result)); });
        this->beamformer_.SetInferenceCallback([this](InferenceResultMeta &&meta)
                                               { this->OnInferenceResult(std::move(meta)); });
        this->beamformer_.SetConsumerGate([this]()
                                          { return this->publisher_ && this->publisher_->HasSession(); });
        this->config_done_ = true;
    }
    catch (const std::exception &e)
    {
        SERVER_LOG(V_ERROR) << "Error in [ServerCore::InitSystemConfigFiles] " << e.what();
    }
}

bool beamedge::ServerCore::RunHardwareSelfTest(std::string *error)
{
    if (!this->config_done_)
    {
        if (error != nullptr)
            *error = "server config not complete";
        return false;
    }
    std::lock_guard<std::mutex> lock(this->mut_bf_); /* LOCK */
    return this->beamformer_.RunHardwareSelfTest(error);
}

bool beamedge::ServerCore::Run()
{
    if (!this->config_done_)
        return false;
    HybridBeamformerConfig config;
    {
        std::lock_guard<std::mutex> lock(this->mut_bf_config_); /* LOCK */
        config = this->bf_config_;
    }
    std::string info;
    {
        std::lock_guard<std::mutex> lock(this->mut_bf_); /* LOCK */
        if (!this->beamformer_.CheckConfigValid(config, &info))
        {
            SERVER_LOG(V_ERROR) << "[server] invalid beamformer config: " << info;
            return false;
        }
        return this->beamformer_.run(config);
    }
}

void beamedge::ServerCore::Stop()
{
    try
    {
        std::lock_guard<std::mutex> lock(this->mut_bf_); /* LOCK */
        this->beamformer_.stop();
    }
    catch (const std::exception &e)
    {
        SERVER_LOG(V_ERROR) << "[server] stop beamformer failed: " << e.what();
    }
}

void beamedge::ServerCore::SetPublisher(const std::shared_ptr<net::FramePublisher> &publisher)
{
    this->publisher_ = publisher;
}

void beamedge::ServerCore::UpdateBeamformerState(const std::string &name, int no_bf_channel)
{
    std::lock_guard<std::mutex> lock(this->mut_status_);
    this->beamformer_name_ = name;
    this->no_bf_channel_ = no_bf_channel;
}

void beamedge::ServerCore::OnBfResult(BeamformerResultMeta &&meta)
{
    if (!this->publisher_ || !this->publisher_->HasSession())
        return;
    auto samples = std::make_shared<std::vector<uint32_t>>(std::move(meta.signal));
    net::BfDataHeader header;
    header.sample_rate_millihz = static_cast<uint32_t>(std::llround(this->beamformer_.HardwareSamplingFrequency() * 1000.0));
    header.sample_count = static_cast<uint32_t>(samples->size());
    header.sample_format = static_cast<uint32_t>(net::SampleFormat::INT32_Q16_16);
    this->publisher_->Publish(net::MakeBfFrame(header, std::move(samples), ++this->bf_sequence_, net::NowNs()));
}

void beamedge::ServerCore::OnScanResult(ScanResult &&result)
{
    if (!this->publisher_ || !this->publisher_->HasSession())
        return;
    auto values = std::make_shared<std::vector<uint16_t>>(std::move(result.scan_result));
    net::ScanDataHeader header;
    header.points_half = static_cast<uint32_t>(result.points_in_hemisphere);
    header.data_points = static_cast<uint32_t>(values->size());
    header.sample_rate_millihz = static_cast<uint32_t>(std::llround(this->beamformer_.HardwareSamplingFrequency() * 1000.0));
    header.alt_min_mdeg = static_cast<int32_t>(std::llround(result.alt_min * 1000.0));
    header.min_power_mdb = static_cast<int32_t>(std::llround(result.min_power_db * 1000.0));
    header.max_power_mdb = static_cast<int32_t>(std::llround(result.max_power_db * 1000.0));
    header.scan_format = static_cast<uint32_t>(net::ScanFormat::UINT16_MINMAX_NORMALIZED);
    this->publisher_->Publish(net::MakeScanFrame(header, std::move(values), ++this->scan_sequence_, net::NowNs()));
}

void beamedge::ServerCore::OnInferenceResult(InferenceResultMeta &&meta)
{
    if (!this->publisher_ || !this->publisher_->HasSession())
        return;
    auto tensor = std::make_shared<std::vector<uint32_t>>(std::move(meta.tensor));
    net::InferenceDataHeader header;
    header.tensor_length = static_cast<uint32_t>(tensor->size());
    header.data_format = static_cast<uint32_t>(net::InferenceFormat::INT32_Q31);
    this->publisher_->Publish(net::MakeInferenceFrame(header, std::move(tensor), ++this->inference_sequence_, net::NowNs()));
}

beamedge::net::ControlResult beamedge::ServerCore::Execute(const std::string &cmd, const nlohmann::json &params)
{
    using beamedge::net::ControlError;

    const bool update_active = this->update_manager_ && this->update_manager_->IsActive();
    if (update_active)
    {
        const bool allowed = (cmd == "ack" || cmd == "get_status" || cmd == "update_status" ||
                              cmd == "update_cancel" || cmd == "get_array_config");
        if (!allowed)
            return Error(ControlError::UPDATING, "update in progress");
    }

    if (cmd == "update_status")
    {
        auto result = Ok();
        if (this->update_manager_)
            result.params = this->update_manager_->StatusJson();
        else
        {
            result.params["state"] = "idle";
            result.params["current_version"] = this->server_version_;
        }
        return result;
    }
    if (cmd == "get_array_config")
        return this->GetArrayConfig();
    if (cmd == "set_array_config")
        return this->SetArrayConfig(params);
    if (cmd == "set_fir_config")
        return this->SetFirConfig(params);
    if (cmd == "model_update_begin")
        return this->ModelUpdateBegin(params);
    if (cmd == "model_update_end")
        return this->ModelUpdateEnd(params);
    if (cmd == "model_update_abort")
        return this->ModelUpdateAbort(params);
    if (cmd == "update_prepare")
    {
        if (!this->CheckUpdateToken(params))
            return Error(ControlError::UNAUTHORIZED, "invalid update token");
        if (!this->update_manager_)
            return Error(ControlError::NOT_READY, "update manager unavailable");
        bool force = false;
        if (params.contains("force"))
        {
            if (params["force"].is_boolean())
                force = params["force"].get<bool>();
            else if (params["force"].is_string())
            {
                const std::string value = params["force"].get<std::string>();
                if (value == "1" || value == "true")
                    force = true;
                else if (value != "0" && value != "false")
                    return Error(ControlError::INVALID_PARAMS, "invalid force");
            }
            else
                return Error(ControlError::INVALID_PARAMS, "invalid force");
        }
        {
            std::lock_guard<std::mutex> lock(this->mut_model_);
            if (this->model_upload_active_)
                return Error(ControlError::BUSY, "model update in progress");
        }
        const bool resume_beamformer = this->resume_beamformer_on_cancel_.load();
        this->resume_beamformer_on_cancel_.store(false);
        bool was_running = false;
        try
        {
            std::lock_guard<std::mutex> lock(this->mut_bf_); /* LOCK */
            was_running = this->beamformer_.isRun();
            if (!this->beamformer_.stop())
                return Error(ControlError::INTERNAL, "failed to stop beamformer");
        }
        catch (const std::exception &e)
        {
            return Error(ControlError::INTERNAL, std::string("failed to stop beamformer: ") + e.what());
        }
        const bool should_resume = resume_beamformer || was_running;
        std::string error;
        if (!this->update_manager_->Prepare(params["token"].get<std::string>(), force, &error))
        {
            if (should_resume)
            {
                HybridBeamformerConfig config;
                {
                    std::lock_guard<std::mutex> lock(this->mut_bf_config_); /* LOCK */
                    config = this->bf_config_;
                }
                try
                {
                    std::lock_guard<std::mutex> lock(this->mut_bf_); /* LOCK */
                    this->beamformer_.run(config);
                }
                catch (...)
                {
                }
            }
            return Error(ControlError::INTERNAL, error);
        }
        this->resume_beamformer_on_cancel_.store(should_resume);
        auto result = Ok();
        result.params["update_port"] = std::to_string(this->server_config_.update_port);
        result.params["current_version"] = this->server_version_;
        result.params["max_chunk_bytes"] = std::to_string(update::UpdateManager::CHUNK_SIZE);
        return result;
    }
    if (cmd == "update_cancel")
    {
        if (!this->CheckUpdateToken(params))
            return Error(ControlError::UNAUTHORIZED, "invalid update token");
        if (!this->update_manager_)
            return Error(ControlError::NOT_READY, "update manager unavailable");
        std::string error;
        if (!this->update_manager_->Cancel(params["token"].get<std::string>(), &error))
            return Error(error == "unauthorized" ? ControlError::UNAUTHORIZED : ControlError::UPDATING, error);
        const bool was_running = this->resume_beamformer_on_cancel_.exchange(false);
        if (was_running)
        {
            HybridBeamformerConfig config;
            {
                std::lock_guard<std::mutex> lock(this->mut_bf_config_); /* LOCK */
                config = this->bf_config_;
            }
            try
            {
                std::string info;
                std::lock_guard<std::mutex> lock(this->mut_bf_); /* LOCK */
                if (!this->beamformer_.CheckConfigValid(config, &info))
                    return Error(ControlError::INVALID_PARAMS, "update cancelled but beamformer config invalid: " + info);
                if (!this->beamformer_.run(config))
                    return Error(ControlError::NOT_READY, "update cancelled but failed to restart beamformer");
            }
            catch (const std::exception &e)
            {
                return Error(ControlError::INTERNAL, std::string("update cancelled but failed to restart beamformer: ") + e.what());
            }
        }
        auto result = Ok();
        result.params["state"] = "idle";
        return result;
    }

    if (cmd == "ack")
    {
        auto result = Ok();
        result.params["protocol_version"] = "1";
        result.params["server_version"] = this->server_version_;
        result.params["capabilities"] = nlohmann::json::object({{"bf", "1"}, {"scan", "1"}, {"inference", this->beamformer_.InferenceReady() ? "1" : "0"}});
        result.params["inference_tensor_length"] = std::to_string(this->beamformer_.InferenceTensorLength());
        result.params["inference_format"] = "q31";

        HybridBeamformerConfig config;
        {
            std::lock_guard<std::mutex> lock(this->mut_bf_config_); /* LOCK */
            config = this->bf_config_;
        }
        nlohmann::json limits;
        limits["min_fs"] = std::to_string(MIN_SAMPLING_FREQUENCY);
        limits["max_fs"] = std::to_string(this->beamformer_.MaxSamplingFrequency());
        limits["min_frequency"] = std::to_string(MIN_BEAMFORMER_FREQUENCY);
        limits["max_frequency"] = std::to_string(this->beamformer_.MaxSamplingFrequency() / 2.0);
        limits["fft_points"] = std::to_string(this->beamformer_.SignalPoints());
        limits["dma_buffer_points"] = std::to_string(config.dma__buffer_points);
        limits["dma_buffer_count"] = std::to_string(config.dma__buffer_count);
        limits["fir_length"] = std::to_string(this->beamformer_.FIRLength());
        limits["fir_min_length"] = std::to_string(this->beamformer_.FIRMinimumLength());
        limits["fir_max_length"] = std::to_string(this->beamformer_.FIRMaximumLength());
        limits["inference_frame_time_ms"] = std::to_string(this->beamformer_.InferenceFrameTimeMs());
        limits["inference_enabled"] = this->beamformer_.InferenceReady() ? "1" : "0";
        limits["max_scan_points"] = std::to_string(MAX_SCANNING_POINTS_IN_HALF);
        limits["min_scan_alt_deg"] = std::to_string(MIN_SCANNING_ALTITUDE_DEG);
        limits["max_wave_velocity"] = std::to_string(MAX_WAVE_VELOCITY);
        result.params["limits"] = limits;
        return result;
    }
    if (cmd == "start")
    {
        HybridBeamformerConfig config;
        {
            std::lock_guard<std::mutex> lock(this->mut_bf_config_); /* LOCK */
            config = this->bf_config_;
        }
        std::lock_guard<std::mutex> lock(this->mut_bf_); /* LOCK */
        std::string info;
        if (!this->beamformer_.CheckConfigValid(config, &info))
            return Error(ControlError::INVALID_PARAMS, info);
        return this->beamformer_.run(config) ? Ok() : Error(ControlError::NOT_READY, "start failed");
    }
    if (cmd == "stop")
    {
        std::lock_guard<std::mutex> lock(this->mut_bf_); /* LOCK */
        return this->beamformer_.stop() ? Ok() : Error(ControlError::INTERNAL, "stop failed");
    }
    if (cmd == "reset")
    {
        HybridBeamformerConfig config;
        {
            std::lock_guard<std::mutex> lock(this->mut_bf_config_); /* LOCK */
            config = this->bf_config_;
        }
        std::lock_guard<std::mutex> lock(this->mut_bf_); /* LOCK */
        bool ok = this->beamformer_.stop();
        ok = this->beamformer_.run(config) && ok;
        return ok ? Ok() : Error(ControlError::NOT_READY, "reset failed");
    }
    if (cmd == "change_beamformer")
    {
        if (!params.contains("beamformer") || !params["beamformer"].is_string())
            return Error(ControlError::INVALID_PARAMS, "missing beamformer");
        const std::string name = params["beamformer"].get<std::string>();
        if (name != "mvdr" && name != "cbf" && name != "dcrcb" && name != "no_bf")
            return Error(ControlError::INVALID_PARAMS, "invalid beamformer");
        int no_bf_channel = 0;
        if (name == "no_bf")
        {
            /* Omitted channel defaults to A1 (index 0). */
            if (params.contains("channel") &&
                !ParseNoBfChannel(params["channel"], &no_bf_channel))
                return Error(ControlError::INVALID_PARAMS, "invalid channel");
        }
        else if (params.contains("channel"))
        {
            return Error(ControlError::INVALID_PARAMS, "channel is only valid for no_bf");
        }
        std::unique_ptr<BeamFormingAlgo> algorithm;
        if (name == "mvdr")
            algorithm = std::make_unique<BF_MVDR>();
        else if (name == "cbf")
            algorithm = std::make_unique<BF_CBF>();
        else if (name == "dcrcb")
            algorithm = std::make_unique<BF_DCRCB>();
        else
            algorithm = std::make_unique<BF_None>(no_bf_channel);
        HybridBeamformerConfig config;
        {
            std::lock_guard<std::mutex> lock(this->mut_bf_config_); /* LOCK */
            config = this->bf_config_;
        }
        std::lock_guard<std::mutex> lock(this->mut_bf_); /* LOCK */
        /* Stop and join the worker threads before replacing the algorithm object */
        if (!this->beamformer_.stop())
            return Error(ControlError::NOT_READY, "beamformer stop failed");
        if (!this->beamformer_.BindBeamformer(std::move(algorithm)))
            return Error(ControlError::NOT_READY, "beamformer change failed");
        /* Name and selected pass-through channel reflect the bound algorithm even if run() fails. */
        this->UpdateBeamformerState(name, no_bf_channel);
        if (!this->beamformer_.run(config))
            return Error(ControlError::NOT_READY, "beamformer change failed");
        auto result = Ok();
        if (name == "no_bf")
        {
            result.params["channel"] = beamedge::ADC_CHANNEL_ADDR_MAP[no_bf_channel];
            result.params["channel_index"] = std::to_string(no_bf_channel);
        }
        return result;
    }
    if (cmd == "change_scan_taper")
    {
        if (!params.contains("taper") || !params["taper"].is_string())
            return Error(ControlError::INVALID_PARAMS, "missing taper");
        beamedge::ScanTaperType taper_type;
        if (!beamedge::ParseScanTaperType(params["taper"].get<std::string>(), &taper_type))
            return Error(ControlError::INVALID_PARAMS, "invalid scan taper (valid: none, chebyshev)");
        ScanningConfig scan_config;
        {
            std::lock_guard<std::mutex> lock(this->mut_scan_config_); /* LOCK */
            scan_config = this->scan_config_;
        }
        if (params.contains("sidelobe_level_db"))
        {
            double sidelobe_level_db = 0.0;
            bool parsed = false;
            if (params["sidelobe_level_db"].is_string())
                parsed = GetDouble(params, "sidelobe_level_db", &sidelobe_level_db);
            else if (params["sidelobe_level_db"].is_number())
            {
                sidelobe_level_db = params["sidelobe_level_db"].get<double>();
                parsed = std::isfinite(sidelobe_level_db);
            }
            if (!parsed)
                return Error(ControlError::INVALID_PARAMS, "invalid sidelobe_level_db");
            scan_config.taper_sidelobe_db = sidelobe_level_db;
        }
        scan_config.taper_type = taper_type;
        HybridBeamformerConfig config;
        {
            std::lock_guard<std::mutex> lock(this->mut_bf_config_); /* LOCK */
            config = this->bf_config_;
        }
        std::lock_guard<std::mutex> lock(this->mut_bf_); /* LOCK */
        std::string info;
        if (!this->beamformer_.CheckScanningConfigValid(scan_config, &info))
            return Error(ControlError::INVALID_PARAMS, info);
        if (!this->beamformer_.ScanOptions(scan_config, config.bf_wave_velocity))
            return Error(ControlError::INTERNAL, "scan options failed");
        {
            std::lock_guard<std::mutex> lock_scan(this->mut_scan_config_); /* LOCK */
            this->scan_config_ = scan_config;
        }
        auto result = Ok();
        result.params["taper"] = beamedge::ScanTaperTypeName(scan_config.taper_type);
        result.params["sidelobe_level_db"] = std::to_string(scan_config.taper_sidelobe_db);
        return result;
    }
    if (cmd == "redirect")
    {
        double alt = 0.0, az = 0.0;
        if (!GetDouble(params, "alt", &alt) || !GetDouble(params, "az", &az) ||
            alt < -90.0 || alt > 90.0 || az < -180.0 || az > 180.0)
            return Error(ControlError::INVALID_PARAMS, "invalid alt/az");
        HybridBeamformerConfig config;
        {
            std::lock_guard<std::mutex> lock(this->mut_bf_config_); /* LOCK */
            config = this->bf_config_;
            config.bf_target__alt = alt;
            config.bf_target__az = az;
        }
        {
            std::lock_guard<std::mutex> lock(this->mut_bf_); /* LOCK */
            if (!this->beamformer_.ReDirect(alt, az, config.bf_wave_velocity))
                return Error(ControlError::INTERNAL, "redirect failed");
        }
        {
            std::lock_guard<std::mutex> lock(this->mut_bf_config_); /* LOCK */
            this->bf_config_ = config;
        }
        return Ok();
    }
    if (cmd == "validate_config")
    {
        HybridBeamformerConfig config;
        {
            std::lock_guard<std::mutex> lock(this->mut_bf_config_); /* LOCK */
            config = this->bf_config_;
        }
        std::string error;
        if (!ParseAlgorithmParams(params, &config, &error))
            return Error(ControlError::INVALID_PARAMS, error);
        this->UpdateDmaBufferConfig(&config);

        std::string info;
        {
            std::lock_guard<std::mutex> lock(this->mut_bf_); /* LOCK */
            if (!this->beamformer_.CheckConfigValid(config, &info))
                return Error(ControlError::INVALID_PARAMS, info);
        }

        const uint32_t fft_points = this->beamformer_.SignalPoints();
        const double df = (fft_points > 0 && config.fs > 0.0)
                              ? config.fs / static_cast<double>(fft_points)
                              : 0.0;
        int band_bins = 0;
        if (df > 0.0 && config.bf_freq__hi > config.bf_freq__lo)
        {
            const double low_index = std::ceil(config.bf_freq__lo / df);
            const double high_index = std::floor(config.bf_freq__hi / df);
            const double count = high_index - low_index + 1.0;
            band_bins = count > 0.0 ? static_cast<int>(count) : 0;
        }

        const uint32_t inference_samples = this->beamformer_.InferenceReady()
                                               ? this->beamformer_.InferenceFrameSamples(config.fs)
                                               : 0;
        std::string warnings;
        if (df > 0.0 && band_bins < 16)
        {
            warnings += "band covers only " + std::to_string(band_bins) +
                        " FFT bins at df=" + std::to_string(df) + " Hz; ";
        }
        if (inference_samples > 0 && config.dma__buffer_points < inference_samples)
        {
            warnings += "DMA buffer " + std::to_string(config.dma__buffer_points) +
                        " is shorter than one inference frame (" +
                        std::to_string(inference_samples) + " samples); ";
        }

        auto result = Ok();
        result.params["frequency_resolution_hz"] = std::to_string(df);
        result.params["band_bins"] = std::to_string(band_bins);
        result.params["inference_frame_samples"] = std::to_string(inference_samples);
        result.params["dma_buffer_points"] = std::to_string(config.dma__buffer_points);
        result.params["fir_length"] = std::to_string(this->beamformer_.FIRLength());
        result.params["snapshot_time_seconds"] =
            std::to_string(fft_points > 0 && config.fs > 0.0
                               ? config.bf_cov_snapshots_window_size *
                                     static_cast<double>(fft_points) / config.fs
                               : 0.0);
        result.params["block_period_seconds"] =
            std::to_string(config.fs > 0.0
                               ? static_cast<double>(config.dma__buffer_points) / config.fs
                               : 0.0);
        result.params["warnings"] = warnings;
        return result;
    }
    if (cmd == "change_algorithm_parameters")
    {
        HybridBeamformerConfig config;
        {
            std::lock_guard<std::mutex> lock(this->mut_bf_config_); /* LOCK */
            config = this->bf_config_;
        }
        std::string error;
        if (!ParseAlgorithmParams(params, &config, &error))
            return Error(ControlError::INVALID_PARAMS, error);
        this->UpdateDmaBufferConfig(&config);
        std::string info;
        {
            std::lock_guard<std::mutex> lock(this->mut_bf_); /* LOCK */
            if (!this->beamformer_.CheckConfigValid(config, &info))
                return Error(ControlError::INVALID_PARAMS, info);
            bool ok = this->beamformer_.stop();
            ok = this->beamformer_.run(config) && ok;
            if (!ok)
                return Error(ControlError::NOT_READY, "apply parameters failed");
        }
        {
            std::lock_guard<std::mutex> lock(this->mut_bf_config_); /* LOCK */
            this->bf_config_ = config;
        }
        return Ok();
    }
    if (cmd == "read_algorithm_parameters")
    {
        HybridBeamformerConfig config;
        {
            std::lock_guard<std::mutex> lock(this->mut_bf_config_); /* LOCK */
            config = this->bf_config_;
        }
        auto result = Ok();
        result.params["fs"] = std::to_string(config.fs);
        result.params["wave_velocity"] = std::to_string(config.bf_wave_velocity);
        result.params["lower_frequency"] = std::to_string(config.bf_freq__lo);
        result.params["upper_frequency"] = std::to_string(config.bf_freq__hi);
        result.params["snapshot_window_size"] = std::to_string(config.bf_cov_snapshots_window_size);
        result.params["covariance_average_index"] = std::to_string(config.bf_cov_freq_average_index);
        return result;
    }
    if (cmd == "enable_scan")
    {
        int points = 0;
        double alt_min = 0.0;
        if (!GetInt(params, "points", &points) || !GetDouble(params, "alt_min", &alt_min) ||
            points <= 0 || points > MAX_SCANNING_POINTS_IN_HALF ||
            alt_min < MIN_SCANNING_ALTITUDE_DEG || alt_min > 90.0)
            return Error(ControlError::INVALID_PARAMS, "invalid scan parameters (alt_min must be in [1, 90] deg)");
        bool use_mvdr_dl = true;
        if (params.contains("algorithm"))
        {
            if (!params["algorithm"].is_string())
                return Error(ControlError::INVALID_PARAMS, "invalid scan algorithm");
            const std::string algorithm = params["algorithm"].get<std::string>();
            if (algorithm == "mvdr_dl")
                use_mvdr_dl = true;
            else if (algorithm == "cbf")
                use_mvdr_dl = false;
            else
                return Error(ControlError::INVALID_PARAMS, "invalid scan algorithm");
        }
        ScanningConfig scan_config;
        {
            std::lock_guard<std::mutex> lock(this->mut_scan_config_); /* LOCK */
            scan_config = this->scan_config_;
            scan_config.points_in_hemisphere = points;
            scan_config.alt_min = alt_min;
            scan_config.use_mvdr_dl = use_mvdr_dl;
        }
        HybridBeamformerConfig config;
        {
            std::lock_guard<std::mutex> lock(this->mut_bf_config_); /* LOCK */
            config = this->bf_config_;
        }
        std::lock_guard<std::mutex> lock(this->mut_bf_); /* LOCK */
        std::string info;
        if (!this->beamformer_.CheckScanningConfigValid(scan_config, &info))
            return Error(ControlError::INVALID_PARAMS, info);
        if (!this->beamformer_.ScanOptions(scan_config, config.bf_wave_velocity))
            return Error(ControlError::INTERNAL, "scan options failed");
        {
            std::lock_guard<std::mutex> lock_scan(this->mut_scan_config_); /* LOCK */
            this->scan_config_ = scan_config;
        }
        if (!this->beamformer_.ScanSwitch())
            this->beamformer_.ScanSwitch(true);
        return Ok();
    }
    if (cmd == "disable_scan")
    {
        std::lock_guard<std::mutex> lock(this->mut_bf_); /* LOCK */
        if (this->beamformer_.ScanSwitch())
            this->beamformer_.ScanSwitch(false);
        return Ok();
    }
    if (cmd == "get_status")
    {
        auto result = Ok();
        result.params["running"] = this->beamformer_.isRun() ? "1" : "0";
        {
            std::lock_guard<std::mutex> lock(this->mut_status_); /* LOCK */
            result.params["beamformer"] = this->beamformer_name_;
            result.params["no_bf_channel"] = beamedge::ADC_CHANNEL_ADDR_MAP[this->no_bf_channel_];
            result.params["no_bf_channel_index"] = std::to_string(this->no_bf_channel_);
        }
        HybridBeamformerConfig config;
        {
            std::lock_guard<std::mutex> lock(this->mut_bf_config_); /* LOCK */
            config = this->bf_config_;
        }
        result.params["fs"] = std::to_string(config.fs);
        {
            std::lock_guard<std::mutex> lock(this->mut_scan_config_); /* LOCK */
            result.params["scan_points"] = std::to_string(this->scan_config_.points_in_hemisphere);
            result.params["scan_alt_min"] = std::to_string(this->scan_config_.alt_min);
            result.params["scan_algorithm"] = this->scan_config_.use_mvdr_dl ? "mvdr_dl" : "cbf";
            result.params["scan_taper"] = beamedge::ScanTaperTypeName(this->scan_config_.taper_type);
            result.params["scan_taper_sidelobe_level_db"] = std::to_string(this->scan_config_.taper_sidelobe_db);
        }
        result.params["scan_enabled"] = this->beamformer_.ScanSwitch() ? "1" : "0";
        result.params["inference_ready"] = this->beamformer_.InferenceReady() ? "1" : "0";
        result.params["inference_tensor_length"] = std::to_string(this->beamformer_.InferenceTensorLength());
        result.params["inference_format"] = "q31";
        result.params["data_client"] = (this->publisher_ && this->publisher_->HasSession()) ? "1" : "0";
        result.params["protocol_version"] = "1";
        result.params["server_version"] = this->server_version_;
        if (this->update_manager_)
            result.params["update_state"] = this->update_manager_->StatusJson()["state"];
        return result;
    }
    return Error(ControlError::UNKNOWN_COMMAND, "unknown command");
}
