#ifndef BEAMEDGE_MOCK_CONTROL_SERVICE_H
#define BEAMEDGE_MOCK_CONTROL_SERVICE_H

#include <algorithm>
#include <atomic>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <mutex>
#include <string>
#include "fpga/fpga_data_conversion.h"
#include "misc/string_parse.h"
#include "server/net/control_worker.h"

namespace beamedge
{
    namespace mock
    {
        class MockControlService : public beamedge::net::IControlService
        {
        public:
            beamedge::net::ControlResult Execute(const std::string &cmd,
                                              const nlohmann::json &params) override
            {
                using beamedge::net::ControlError;
                using beamedge::net::ControlResult;

                if (cmd == "ack")
                {
                    ControlResult result = Ok();
                    result.params["protocol_version"] = "1";
                    result.params["server_version"] = "mock-1";
                    result.params["capabilities"] = nlohmann::json::object({{"bf", "1"}, {"scan", "1"}, {"inference", "0"}});
                    result.params["inference_tensor_length"] = "0";
                    result.params["inference_format"] = "q31";
                    result.params["limits"] = nlohmann::json::object({
                        {"min_fs", "10.0"},
                        {"max_fs", "120000.0"},
                        {"min_frequency", "10.0"},
                        {"max_frequency", "60000.0"},
                        {"fft_points", "512"},
                        {"dma_buffer_points", "8192"},
                        {"dma_buffer_count", "20"},
                        {"fir_length", "256"},
                        {"fir_min_length", "16"},
                        {"fir_max_length", "512"},
                        {"inference_frame_time_ms", "15.0"},
                        {"inference_enabled", "0"},
                        {"max_scan_points", "10000"},
                        {"min_scan_alt_deg", "1.000000"},
                        {"max_wave_velocity", "100000.0"}});
                    return result;
                }
                if (cmd == "ping")
                {
                    ControlResult result = Ok();
                    const auto now = std::chrono::system_clock::now().time_since_epoch();
                    result.params["server_time_ns"] = std::to_string(
                        std::chrono::duration_cast<std::chrono::nanoseconds>(now).count());
                    return result;
                }
                if (cmd == "start")
                {
                    this->running_ = true;
                    return Ok();
                }
                if (cmd == "stop")
                {
                    this->running_ = false;
                    return Ok();
                }
                if (cmd == "reset")
                {
                    this->running_ = true;
                    return Ok();
                }
                if (cmd == "change_beamformer")
                {
                    if (!params.contains("beamformer") || !params["beamformer"].is_string())
                        return Err(ControlError::INVALID_PARAMS, "missing beamformer");
                    const std::string name = params["beamformer"].get<std::string>();
                    if (name != "mvdr" && name != "cbf" && name != "dcrcb" && name != "no_bf")
                        return Err(ControlError::INVALID_PARAMS, "invalid beamformer");
                    int no_bf_channel = 0;
                    {
                        std::lock_guard<std::mutex> lock(this->mut_);
                        no_bf_channel = this->no_bf_channel_;
                    }
                    if (params.contains("channel"))
                    {
                        if (name != "no_bf")
                            return Err(ControlError::INVALID_PARAMS, "channel is only valid for no_bf");
                        int parsed_channel = 0;
                        if (!ParseNoBfChannel(params["channel"], &parsed_channel))
                            return Err(ControlError::INVALID_PARAMS, "invalid channel");
                        no_bf_channel = parsed_channel;
                    }
                    {
                        std::lock_guard<std::mutex> lock(this->mut_);
                        this->beamformer_ = name;
                        this->no_bf_channel_ = no_bf_channel;
                    }
                    if (name == "no_bf")
                    {
                        ControlResult result = Ok();
                        result.params["channel"] = beamedge::ADC_CHANNEL_ADDR_MAP[no_bf_channel];
                        result.params["channel_index"] = std::to_string(no_bf_channel);
                        return result;
                    }
                    return Ok();
                }
                if (cmd == "redirect")
                {
                    if (!params.contains("alt") || !params.contains("az") ||
                        !params["alt"].is_string() || !params["az"].is_string())
                        return Err(ControlError::INVALID_PARAMS, "missing alt/az");
                    const double alt = ParseDouble(params["alt"].get<std::string>());
                    const double az = ParseDouble(params["az"].get<std::string>());
                    if (!std::isfinite(alt) || !std::isfinite(az) ||
                        alt < -90.0 || alt > 90.0 || az < -180.0 || az > 180.0)
                        return Err(ControlError::INVALID_PARAMS, "alt/az out of range");
                    return Ok();
                }
                if (cmd == "change_algorithm_parameters")
                {
                    double fs = this->fs_.load();
                    double wave_velocity = this->wave_velocity_.load();
                    double lo = this->freq_lo_.load();
                    double hi = this->freq_hi_.load();
                    double snapshot = this->snapshot_window_size_.load();
                    double covariance = this->covariance_average_index_.load();
                    if (!AssignDoubleField(params, "fs", &fs) ||
                        !AssignDoubleField(params, "wave_velocity", &wave_velocity) ||
                        !AssignDoubleField(params, "lower_frequency", &lo) ||
                        !AssignDoubleField(params, "upper_frequency", &hi) ||
                        !AssignDoubleField(params, "snapshot_window_size", &snapshot) ||
                        !AssignDoubleField(params, "covariance_average_index", &covariance))
                        return Err(ControlError::INVALID_PARAMS, "invalid algorithm parameters");
                    std::string error;
                    if (!ValidateAlgorithmConfig(fs, wave_velocity, lo, hi, snapshot, covariance, &error))
                        return Err(ControlError::INVALID_PARAMS, error);
                    this->fs_ = fs;
                    this->wave_velocity_ = wave_velocity;
                    this->freq_lo_ = lo;
                    this->freq_hi_ = hi;
                    this->snapshot_window_size_ = snapshot;
                    this->covariance_average_index_ = covariance;
                    return Ok();
                }
                if (cmd == "validate_config")
                {
                    double fs = this->fs_.load();
                    double wave_velocity = this->wave_velocity_.load();
                    double lo = this->freq_lo_.load();
                    double hi = this->freq_hi_.load();
                    double snapshot = this->snapshot_window_size_.load();
                    double covariance = this->covariance_average_index_.load();
                    if (!AssignDoubleField(params, "fs", &fs) ||
                        !AssignDoubleField(params, "wave_velocity", &wave_velocity) ||
                        !AssignDoubleField(params, "lower_frequency", &lo) ||
                        !AssignDoubleField(params, "upper_frequency", &hi) ||
                        !AssignDoubleField(params, "snapshot_window_size", &snapshot) ||
                        !AssignDoubleField(params, "covariance_average_index", &covariance))
                        return Err(ControlError::INVALID_PARAMS, "invalid algorithm parameters");
                    std::string error;
                    if (!ValidateAlgorithmConfig(fs, wave_velocity, lo, hi, snapshot, covariance, &error))
                        return Err(ControlError::INVALID_PARAMS, error);

                    const double df = fs / 512.0;
                    const double low_index = std::ceil(lo / df);
                    const double high_index = std::floor(hi / df);
                    const int band_bins = high_index >= low_index
                                              ? static_cast<int>(high_index - low_index + 1.0)
                                              : 0;
                    std::string warnings;
                    if (band_bins < 16)
                    {
                        warnings += "band covers only " + std::to_string(band_bins) +
                                    " FFT bins at df=" + std::to_string(df) + " Hz; ";
                    }
                    ControlResult result = Ok();
                    result.params["frequency_resolution_hz"] = std::to_string(df);
                    result.params["band_bins"] = std::to_string(band_bins);
                    result.params["inference_frame_samples"] = "0";
                    result.params["dma_buffer_points"] = "8192";
                    result.params["fir_length"] = "256";
                    result.params["snapshot_time_seconds"] = std::to_string(snapshot * 512.0 / fs);
                    result.params["block_period_seconds"] = std::to_string(8192.0 / fs);
                    result.params["warnings"] = warnings;
                    return result;
                }
                if (cmd == "read_algorithm_parameters")
                {
                    ControlResult result = Ok();
                    result.params["fs"] = std::to_string(this->fs_.load());
                    result.params["wave_velocity"] = std::to_string(this->wave_velocity_.load());
                    result.params["lower_frequency"] = std::to_string(this->freq_lo_.load());
                    result.params["upper_frequency"] = std::to_string(this->freq_hi_.load());
                    result.params["snapshot_window_size"] = std::to_string(this->snapshot_window_size_.load());
                    result.params["covariance_average_index"] = std::to_string(this->covariance_average_index_.load());
                    return result;
                }
                if (cmd == "change_scan_taper")
                {
                    if (!params.contains("taper") || !params["taper"].is_string())
                        return Err(ControlError::INVALID_PARAMS, "missing taper");
                    const std::string taper = params["taper"].get<std::string>();
                    if (taper != "none" && taper != "chebyshev")
                        return Err(ControlError::INVALID_PARAMS, "invalid scan taper");
                    double sidelobe_level_db = 30.0;
                    {
                        std::lock_guard<std::mutex> lock(this->mut_);
                        sidelobe_level_db = this->scan_taper_sidelobe_db_;
                    }
                    if (params.contains("sidelobe_level_db"))
                    {
                        if (!params["sidelobe_level_db"].is_string())
                            return Err(ControlError::INVALID_PARAMS, "invalid sidelobe_level_db");
                        sidelobe_level_db = ParseDouble(params["sidelobe_level_db"].get<std::string>());
                    }
                    if (!std::isfinite(sidelobe_level_db) || sidelobe_level_db < 10.0 || sidelobe_level_db > 80.0)
                        return Err(ControlError::INVALID_PARAMS, "sidelobe_level_db out of range (valid: [10, 80] dB)");
                    {
                        std::lock_guard<std::mutex> lock(this->mut_);
                        this->scan_taper_ = taper;
                        this->scan_taper_sidelobe_db_ = sidelobe_level_db;
                    }
                    ControlResult result = Ok();
                    result.params["taper"] = taper;
                    result.params["sidelobe_level_db"] = std::to_string(sidelobe_level_db);
                    return result;
                }
                if (cmd == "enable_scan")
                {
                    if (!params.contains("points") || !params.contains("alt_min") ||
                        !params["points"].is_string() || !params["alt_min"].is_string())
                        return Err(ControlError::INVALID_PARAMS, "missing points/alt_min");
                    int points = 0;
                    const double alt_min = ParseDouble(params["alt_min"].get<std::string>());
                    try
                    {
                        points = std::stoi(params["points"].get<std::string>());
                    }
                    catch (...)
                    {
                        return Err(ControlError::INVALID_PARAMS, "invalid points");
                    }
                    if (points <= 0 || points > 10000 || !std::isfinite(alt_min) || alt_min < 1.0 || alt_min > 90.0)
                        return Err(ControlError::INVALID_PARAMS, "scan parameters out of range (alt_min must be in [1, 90] deg)");
                    bool use_mvdr_dl = true;
                    if (params.contains("algorithm"))
                    {
                        if (!params["algorithm"].is_string())
                            return Err(ControlError::INVALID_PARAMS, "invalid scan algorithm");
                        const std::string algorithm = params["algorithm"].get<std::string>();
                        if (algorithm == "mvdr_dl")
                            use_mvdr_dl = true;
                        else if (algorithm == "cbf")
                            use_mvdr_dl = false;
                        else
                            return Err(ControlError::INVALID_PARAMS, "invalid scan algorithm");
                    }
                    this->scan_points_ = points;
                    this->scan_alt_min_ = alt_min;
                    this->scan_use_mvdr_dl_ = use_mvdr_dl;
                    this->scan_enabled_ = true;
                    return Ok();
                }
                if (cmd == "disable_scan")
                {
                    this->scan_enabled_ = false;
                    return Ok();
                }
                if (cmd == "get_status")
                {
                    ControlResult result = Ok();
                    result.params["running"] = this->running_.load() ? "1" : "0";
                    {
                        std::lock_guard<std::mutex> lock(this->mut_);
                        result.params["beamformer"] = this->beamformer_;
                        result.params["no_bf_channel"] = beamedge::ADC_CHANNEL_ADDR_MAP[this->no_bf_channel_];
                        result.params["no_bf_channel_index"] = std::to_string(this->no_bf_channel_);
                        result.params["scan_taper"] = this->scan_taper_;
                        result.params["scan_taper_sidelobe_level_db"] = std::to_string(this->scan_taper_sidelobe_db_);
                    }
                    result.params["fs"] = std::to_string(this->fs_.load());
                    result.params["scan_enabled"] = this->scan_enabled_.load() ? "1" : "0";
                    result.params["scan_points"] = std::to_string(this->scan_points_.load());
                    result.params["scan_alt_min"] = std::to_string(this->scan_alt_min_.load());
                    result.params["scan_algorithm"] = this->scan_use_mvdr_dl_.load() ? "mvdr_dl" : "cbf";
                    result.params["inference_ready"] = "0";
                    result.params["inference_tensor_length"] = "0";
                    result.params["inference_format"] = "q31";
                    result.params["protocol_version"] = "1";
                    return result;
                }
                return Err(ControlError::UNKNOWN_COMMAND, "unknown command");
            }

            bool IsRunning() const { return this->running_.load(); }
            bool IsScanEnabled() const { return this->scan_enabled_.load(); }
            int ScanPoints() const { return this->scan_points_.load(); }
            double ScanAltMin() const { return this->scan_alt_min_.load(); }
            double SampleRate() const { return this->fs_.load(); }

        private:
            static beamedge::net::ControlResult Ok()
            {
                beamedge::net::ControlResult result;
                result.ok = true;
                result.error = static_cast<int>(beamedge::net::ControlError::OK);
                return result;
            }

            static beamedge::net::ControlResult Err(beamedge::net::ControlError code, const std::string &info)
            {
                beamedge::net::ControlResult result;
                result.ok = false;
                result.error = static_cast<int>(code);
                result.info = info;
                return result;
            }

            static bool ParseNoBfChannel(const nlohmann::json &value, int *channel_index)
            {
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

            static double ParseDouble(const std::string &value)
            {
                try
                {
                    return std::stod(value);
                }
                catch (...)
                {
                    return std::nan("");
                }
            }

            static bool AssignDoubleField(const nlohmann::json &params, const std::string &key, double *target)
            {
                if (!params.contains(key))
                    return true;
                if (!params[key].is_string())
                    return false;
                const double value = ParseDouble(params[key].get<std::string>());
                if (!std::isfinite(value))
                    return false;
                *target = value;
                return true;
            }

            static bool ValidateAlgorithmConfig(double fs,
                                                double wave_velocity,
                                                double lo,
                                                double hi,
                                                double snapshot,
                                                double covariance,
                                                std::string *error)
            {
                if (!(fs >= 10.0 && fs <= 120000.0))
                {
                    *error = "fs out of range";
                    return false;
                }
                if (!(wave_velocity > 0.0 && wave_velocity <= 100000.0))
                {
                    *error = "invalid wave_velocity";
                    return false;
                }
                if (!(lo >= 10.0 && hi >= 10.0 && lo < hi && hi < fs / 2.0))
                {
                    *error = "band out of range";
                    return false;
                }
                if (!(snapshot >= 1.0))
                {
                    *error = "invalid snapshot_window_size";
                    return false;
                }
                if (!(covariance >= 0.0 && covariance < 1.0))
                {
                    *error = "invalid covariance_average_index";
                    return false;
                }
                return true;
            }

            std::atomic<bool> running_{false};
            std::atomic<bool> scan_enabled_{false};
            std::atomic<int> scan_points_{100};
            std::atomic<double> scan_alt_min_{15.0};
            std::atomic<bool> scan_use_mvdr_dl_{true};
            std::atomic<double> fs_{60000.0};
            std::atomic<double> wave_velocity_{346.0};
            std::atomic<double> freq_lo_{500.0};
            std::atomic<double> freq_hi_{3000.0};
            std::atomic<double> snapshot_window_size_{30.0};
            std::atomic<double> covariance_average_index_{0.8};
            std::mutex mut_;
            std::string beamformer_ = "mvdr";
            int no_bf_channel_ = 0;
            std::string scan_taper_ = "chebyshev";
            double scan_taper_sidelobe_db_ = 30.0;
        };
    }
}

#endif
