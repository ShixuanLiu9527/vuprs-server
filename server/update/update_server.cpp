#include <cerrno>
#include <cstring>
#include <sys/socket.h>
#include <sys/time.h>
#include "logger/log_manager.h"
#include "server/update/update_server.h"

#define UPDATE_LOG(level) _LOG(this->logger_ ? this->logger_ : spdlog::default_logger(), level)

namespace
{
    bool GetString(const nlohmann::json &json_data, const char *key, std::string *value)
    {
        if (!json_data.contains(key) || !json_data[key].is_string())
            return false;
        *value = json_data[key].get<std::string>();
        return true;
    }

    bool GetU64(const nlohmann::json &json_data, const char *key, uint64_t *value)
    {
        if (!json_data.contains(key))
            return false;
        if (json_data[key].is_string())
        {
            try
            {
                *value = std::stoull(json_data[key].get<std::string>());
                return true;
            }
            catch (...)
            {
                return false;
            }
        }
        if (json_data[key].is_number_unsigned() || json_data[key].is_number_integer())
        {
            *value = json_data[key].get<uint64_t>();
            return true;
        }
        return false;
    }
}

beamedge::update::UpdateServer::UpdateServer(uint16_t port,
                                          std::shared_ptr<UpdateManager> manager,
                                          std::shared_ptr<spdlog::logger> logger)
    : port_(port),
      manager_(std::move(manager)),
      logger_(std::move(logger)),
      acceptor_(this->io_)
{
}

beamedge::update::UpdateServer::~UpdateServer()
{
    this->Stop();
}

bool beamedge::update::UpdateServer::Start(std::string *error)
{
    if (this->started_)
        return true;
    if (!this->manager_)
    {
        if (error)
            *error = "update manager is null";
        return false;
    }

    asio::error_code ec;
    const asio::ip::tcp::endpoint endpoint(asio::ip::make_address("0.0.0.0", ec), this->port_);
    if (ec)
    {
        if (error)
            *error = "invalid update bind address";
        return false;
    }
    this->acceptor_.open(endpoint.protocol(), ec);
    if (!ec)
        this->acceptor_.set_option(asio::socket_base::reuse_address(true), ec);
    if (!ec)
        this->acceptor_.bind(endpoint, ec);
    if (!ec)
        this->acceptor_.listen(asio::socket_base::max_listen_connections, ec);
    if (ec)
    {
        if (error)
            *error = "cannot listen on update port " + std::to_string(this->port_) + ": " + ec.message();
        this->acceptor_.close(ec);
        return false;
    }

    this->io_.restart();
    this->stop_.store(false);
    this->started_ = true;
    this->DoAccept();
    this->thread_ = std::thread([this]()
                                { this->io_.run(); });
    return true;
}

void beamedge::update::UpdateServer::Stop()
{
    if (!this->started_)
        return;
    this->stop_.store(true);
    this->io_.stop();
    if (this->thread_.joinable())
        this->thread_.join();
    asio::error_code ec;
    this->acceptor_.close(ec);
    this->started_ = false;
}

void beamedge::update::UpdateServer::DoAccept()
{
    if (this->stop_.load())
        return;
    this->acceptor_.async_accept(
        [this](const asio::error_code &ec, Tcp::socket socket)
        {
            if (this->stop_.load())
                return;
            if (ec)
            {
                if (ec != asio::error::operation_aborted)
                    this->DoAccept();
                return;
            }
            this->HandleConnection(std::move(socket));
            if (!this->stop_.load())
                this->DoAccept();
        });
}

bool beamedge::update::UpdateServer::ReadExact(Tcp::socket &socket, uint8_t *data, size_t length)
{
    size_t done = 0;
    while (done < length)
    {
        if (this->stop_.load())
            return false;
        asio::error_code ec;
        const size_t n = socket.read_some(asio::buffer(data + done, length - done), ec);
        if (n > 0)
            done += n;
        if (ec)
        {
            if (this->stop_.load())
                return false;
            const int value = ec.value();
            if (value == EAGAIN || value == EWOULDBLOCK || value == EINTR)
                continue;
            return false;
        }
        if (n == 0 && !ec)
            return false;
    }
    return true;
}

bool beamedge::update::UpdateServer::ReadFrame(Tcp::socket &socket,
                                            net::FrameHeader *header,
                                            std::vector<uint8_t> *payload)
{
    std::array<uint8_t, net::FRAME_HEADER_SIZE> header_bytes{};
    if (!this->ReadExact(socket, header_bytes.data(), header_bytes.size()))
        return false;
    std::string error;
    if (!net::DecodeFrameHeader(header_bytes.data(), header_bytes.size(), header, &error))
    {
        UPDATE_LOG(V_WARN) << "[update] invalid frame header: " << error;
        return false;
    }
    if (header->payload_bytes > net::MAX_PAYLOAD_BYTES)
    {
        UPDATE_LOG(V_WARN) << "[update] payload too large: " << header->payload_bytes;
        return false;
    }
    payload->resize(header->payload_bytes);
    if (payload->empty())
        return true;
    return this->ReadExact(socket, payload->data(), payload->size());
}

bool beamedge::update::UpdateServer::WriteJson(Tcp::socket &socket,
                                            net::MessageType type,
                                            uint32_t request_id,
                                            const nlohmann::json &json)
{
    const std::string payload = json.dump();
    net::FrameHeader header;
    header.version = net::PROTOCOL_VERSION;
    header.type = type;
    header.payload_bytes = static_cast<uint32_t>(payload.size());
    header.request_id = request_id;
    header.sequence = 0;
    header.timestamp_ns = net::NowNs();
    const auto header_bytes = net::EncodeFrameHeader(header);
    const auto write_all = [&socket](const uint8_t *data, size_t length)
    {
        size_t done = 0;
        while (done < length)
        {
            asio::error_code ec;
            const size_t n = socket.write_some(asio::buffer(data + done, length - done), ec);
            if (n > 0)
                done += n;
            if (ec)
            {
                const int value = ec.value();
                if (value == EAGAIN || value == EWOULDBLOCK || value == EINTR)
                    continue;
                return false;
            }
            if (n == 0 && !ec)
                return false;
        }
        return true;
    };
    if (!write_all(header_bytes.data(), header_bytes.size()))
        return false;
    if (!payload.empty() && !write_all(reinterpret_cast<const uint8_t *>(payload.data()), payload.size()))
        return false;
    return true;
}

void beamedge::update::UpdateServer::HandleConnection(Tcp::socket socket)
{
    asio::error_code ec;
    socket.set_option(Tcp::no_delay(true), ec);
    struct timeval timeout;
    timeout.tv_sec = 1;
    timeout.tv_usec = 0;
    setsockopt(socket.native_handle(), SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof(timeout));

    const auto send_ready = [this, &socket](bool ok, const nlohmann::json &extra)
    {
        nlohmann::json json_data = extra;
        json_data["ok"] = ok;
        this->WriteJson(socket, net::MessageType::UPDATE_READY, 0, json_data);
    };
    const auto send_result = [this, &socket](bool ok, const nlohmann::json &extra)
    {
        nlohmann::json json_data = extra;
        json_data["ok"] = ok;
        this->WriteJson(socket, net::MessageType::UPDATE_RESULT, 0, json_data);
    };

    net::FrameHeader header;
    std::vector<uint8_t> payload;
    if (!this->ReadFrame(socket, &header, &payload))
        return;
    if (header.type != net::MessageType::UPDATE_HELLO)
    {
        send_result(false, {{"state", "failed"}, {"error", "unexpected_frame"}, {"info", "expected UPDATE_HELLO"}});
        return;
    }

    nlohmann::json hello;
    try
    {
        hello = nlohmann::json::parse(payload.begin(), payload.end());
    }
    catch (...)
    {
        send_ready(false, {{"error", "invalid_json"}, {"info", "invalid UPDATE_HELLO json"}});
        return;
    }
    if (!hello.is_object())
    {
        send_ready(false, {{"error", "invalid_json"}, {"info", "UPDATE_HELLO must be an object"}});
        return;
    }

    std::string token;
    std::string sha256;
    uint64_t size = 0;
    if (!GetString(hello, "token", &token) ||
        !GetString(hello, "sha256", &sha256) ||
        !GetU64(hello, "size", &size))
    {
        send_ready(false, {{"error", "invalid_params"}, {"info", "token, size and sha256 are required"}});
        return;
    }

    uint64_t resume_offset = 0;
    uint64_t chunk_size = 0;
    std::string error;
    if (!this->manager_->BeginUpload(token, size, sha256, &resume_offset, &chunk_size, &error))
    {
        send_ready(false, {{"error", "begin_upload_failed"}, {"info", error}});
        UPDATE_LOG(V_WARN) << "[update] begin upload failed: " << error;
        return;
    }
    send_ready(true, {{"resume_offset", std::to_string(resume_offset)},
                      {"chunk_size", std::to_string(chunk_size)}});

    while (!this->stop_.load())
    {
        if (!this->ReadFrame(socket, &header, &payload))
            return;
        if (header.type == net::MessageType::UPDATE_CHUNK)
        {
            uint64_t received = 0;
            if (!this->manager_->WriteChunk(header.sequence,
                                            payload.empty() ? nullptr : payload.data(),
                                            payload.size(),
                                            &received,
                                            &error))
            {
                this->WriteJson(socket, net::MessageType::UPDATE_ACK, header.request_id,
                                {{"ok", false}, {"error", "chunk_failed"}, {"info", error}});
                return;
            }
            if (!this->WriteJson(socket, net::MessageType::UPDATE_ACK, header.request_id,
                                 {{"ok", true}, {"received", std::to_string(received)}}))
                return;
            continue;
        }
        if (header.type == net::MessageType::UPDATE_FINISH)
        {
            std::string info;
            if (!this->manager_->FinishUpload(token, &error, &info))
            {
                send_result(false, {{"state", "failed"}, {"error", "verify_failed"}, {"info", error}});
                UPDATE_LOG(V_WARN) << "[update] finish failed: " << error;
                return;
            }
            send_result(true, {{"state", "applying"}, {"info", info}});
            UPDATE_LOG(V_INFO) << "[update] package accepted, updater starting";
            return;
        }
        send_result(false, {{"state", "failed"}, {"error", "unexpected_frame"},
                            {"info", "expected UPDATE_CHUNK or UPDATE_FINISH"}});
        return;
    }
}
