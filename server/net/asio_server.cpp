#include <utility>
#include "logger/log_manager.h"
#include "server/net/asio_server.h"

#define NET_LOG(level) _LOG(this->config_.logger, level)

beamedge::net::AsioServer::AsioServer(AsioServerConfig config, std::shared_ptr<IControlService> service)
    : config_(std::move(config)),
      service_(std::move(service)),
      acceptor_(io_),
      publisher_(std::make_shared<FramePublisher>())
{
    if (this->config_.data_queue_frames == 0)
        this->config_.data_queue_frames = 1;
    if (this->config_.control_queue_frames == 0)
        this->config_.control_queue_frames = 1;
    if (this->config_.control_worker_queue == 0)
        this->config_.control_worker_queue = 1;
    if (this->config_.max_payload_bytes == 0)
        this->config_.max_payload_bytes = MAX_PAYLOAD_BYTES;
    if (!this->config_.logger)
        this->config_.logger = spdlog::default_logger();
}

beamedge::net::AsioServer::~AsioServer()
{
    this->Stop();
}

bool beamedge::net::AsioServer::Start(std::string *error)
{
    if (this->started_)
        return true;
    if (!this->service_)
    {
        if (error)
            *error = "control service is null";
        return false;
    }

    asio::error_code ec;
    const auto address = asio::ip::make_address(this->config_.bind_address, ec);
    if (ec)
    {
        if (error)
            *error = "invalid bind address: " + ec.message();
        return false;
    }
    const asio::ip::tcp::endpoint endpoint(address, this->config_.port);

    this->acceptor_.open(endpoint.protocol(), ec);
    if (!ec)
        this->acceptor_.set_option(asio::socket_base::reuse_address(true), ec);
    if (!ec)
        this->acceptor_.bind(endpoint, ec);
    if (!ec)
        this->acceptor_.listen(asio::socket_base::max_listen_connections, ec);
    if (ec)
    {
        const std::string message = "cannot listen on " + this->config_.bind_address + ":" +
                                    std::to_string(this->config_.port) + ": " + ec.message();
        this->acceptor_.close(ec);
        if (error)
            *error = message;
        return false;
    }

    this->bound_port_ = this->acceptor_.local_endpoint(ec).port();
    this->control_ = std::make_shared<ControlWorker>(this->service_, this->config_.control_worker_queue);
    this->control_->Start();
    this->started_ = true;
    this->stopped_ = false;
    this->DoAccept();
    return true;
}

void beamedge::net::AsioServer::Stop()
{
    if (this->stopped_)
        return;
    this->stopped_ = true;
    asio::error_code ec;
    this->acceptor_.close(ec);
    if (this->session_)
    {
        this->publisher_->ResetSession(this->session_.get());
        this->session_->Close();
        this->session_.reset();
    }
    if (this->control_)
        this->control_->Stop();
    this->io_.stop();
}

void beamedge::net::AsioServer::DoAccept()
{
    if (this->stopped_)
        return;
    this->acceptor_.async_accept(
        [this](const asio::error_code &ec, asio::ip::tcp::socket socket)
        {
            this->OnAccept(ec, std::move(socket));
        });
}

void beamedge::net::AsioServer::OnAccept(const asio::error_code &ec, asio::ip::tcp::socket socket)
{
    if (this->stopped_)
        return;
    if (ec)
    {
        if (ec != asio::error::operation_aborted)
        {
            NET_LOG(V_ERROR) << "[net] accept failed: " << ec.message();
        }
        this->DoAccept();
        return;
    }

    SessionOptions options;
    options.max_payload_bytes = this->config_.max_payload_bytes;
    options.data_queue_frames = this->config_.data_queue_frames;
    options.control_queue_frames = this->config_.control_queue_frames;
    options.logger = this->config_.logger;

    auto session = std::make_shared<Session>(
        this->io_, std::move(socket), this->control_, options,
        [this](Session *closed)
        { this->OnSessionClosed(closed); });

    auto old = this->session_;
    this->session_ = session;
    this->publisher_->SetSession(session);
    if (old)
        old->Close();
    session->Start();
    NET_LOG(V_INFO) << "[net] client connected: " << session->Remote();

    this->DoAccept();
}

void beamedge::net::AsioServer::OnSessionClosed(Session *session)
{
    if (this->session_.get() != session)
        return;
    this->publisher_->ResetSession(session);
    this->session_.reset();
    NET_LOG(V_INFO) << "[net] client disconnected.";
}
