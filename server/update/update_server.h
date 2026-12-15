#ifndef BEAMEDGE_SERVER_UPDATE_SERVER_H
#define BEAMEDGE_SERVER_UPDATE_SERVER_H

#include <atomic>
#include <cstdint>
#include <memory>
#include <string>
#include <thread>
#include <vector>
#include "asio.hpp"
#include "server/net/frame.h"
#include "server/update/update_manager.h"

namespace spdlog
{
    class logger;
}

namespace beamedge
{
    namespace update
    {
        /**
         * @brief Dedicated TCP server for the update upload protocol.
         *
         * Listens on the update port (default 8081) and accepts one update
         * connection at a time. The connection is authenticated with the static
         * token from server_config.json and handled on a dedicated thread.
         */
        class UpdateServer
        {
        public:
            UpdateServer(uint16_t port,
                         std::shared_ptr<UpdateManager> manager,
                         std::shared_ptr<spdlog::logger> logger);
            ~UpdateServer();

            UpdateServer(const UpdateServer &) = delete;
            UpdateServer &operator=(const UpdateServer &) = delete;

            bool Start(std::string *error);
            void Stop();

        private:
            using Tcp = asio::ip::tcp;

            void DoAccept();
            void HandleConnection(Tcp::socket socket);
            bool ReadExact(Tcp::socket &socket, uint8_t *data, size_t length);
            bool ReadFrame(Tcp::socket &socket, net::FrameHeader *header, std::vector<uint8_t> *payload);
            bool WriteJson(Tcp::socket &socket,
                           net::MessageType type,
                           uint32_t request_id,
                           const nlohmann::json &json);

            uint16_t port_;
            std::shared_ptr<UpdateManager> manager_;
            std::shared_ptr<spdlog::logger> logger_;
            asio::io_context io_;
            Tcp::acceptor acceptor_;
            std::thread thread_;
            std::atomic<bool> stop_{false};
            bool started_ = false;
        };
    }
}

#endif
