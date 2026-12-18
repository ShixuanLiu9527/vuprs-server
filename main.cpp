#include <csignal>
#include <iostream>
#include <memory>
#include <string>
#include <vector>
#include "asio.hpp"
#include "server/net/asio_server.h"
#include "server/server_core.h"
#include "server/update/update_server.h"
#include "logger/check.h"

static void PrintUsage(const char *program)
{
    std::cout << "Usage: " << program << "\n"
              << "  --server-config <json>\n"
              << "  --fpga-config <json>\n"
              << "  --array-config <json>\n"
              << "  --fir-config <json>\n"
              << "  --inference-config <json>\n"
              << "  --hybrid-bf-default-config <json>\n"
              << "  --logger-config <json>\n"
              << "  --no-self-test  disable the startup FPGA hardware self-test\n"
              << "  --help\n";
}

static void ParseArgs(const std::vector<std::string> &args,
                      beamedge::SystemConfigFiles *configs,
                      bool *enable_self_test)
{
    PARAM_CHECK(args.size() == 15 || args.size() == 16,
                "beamedge-server", " Invalid command with arg size = " + std::to_string(args.size()));
    PARAM_CHECK(args[1] == "--server-config" &&
                    args[3] == "--fpga-config" &&
                    args[5] == "--array-config" &&
                    args[7] == "--fir-config" &&
                    args[9] == "--inference-config" &&
                    args[11] == "--hybrid-bf-default-config" &&
                    args[13] == "--logger-config",
                "beamedge-server", " Invalid command.");
    *enable_self_test = true;
    if (args.size() == 16)
    {
        PARAM_CHECK(args[15] == "--no-self-test", "beamedge-server", " Invalid command.");
        *enable_self_test = false;
    }
    configs->server_config_json = args[2];
    configs->fpga_config_json = args[4];
    configs->bf_array_config_json = args[6];
    configs->fir_config_json = args[8];
    configs->inference_model_config_json = args[10];
    configs->hybrid_default_config_json = args[12];
    configs->logger_configs.InitFromJson(args[14]);
}

int main(int argc, char *argv[])
{
    std::vector<std::string> args;
    args.resize(argc);
    for (int i = 0; i < argc; i++)
        args[i] = std::string(argv[i]);

    if (argc == 2 && (args[1] == "--help" || args[1] == "-h"))
    {
        PrintUsage(argv[0]);
        return 0;
    }

    try
    {
#ifdef SIGPIPE
        std::signal(SIGPIPE, SIG_IGN);
#endif

        beamedge::SystemConfigFiles configs;
        bool enable_self_test = true;
        ParseArgs(args, &configs, &enable_self_test);

        auto core = std::make_shared<beamedge::ServerCore>();
        core->InitSystemConfigFiles(configs);
        RUNTIME_CHECK(core->ConfigDone(), "beamedge-server", "Error occurred in configuration, the server has been killed.");
        if (enable_self_test)
        {
            std::string self_test_error;
            if (!core->RunHardwareSelfTest(&self_test_error))
                RUNTIME_CHECK(false, "beamedge-server", "Hardware self-test failed: " + self_test_error);
            std::cout << "[server] hardware self-test passed" << std::endl;
        }

        beamedge::net::AsioServerConfig net_config;
        net_config.bind_address = "0.0.0.0";
        net_config.port = core->Port();
        net_config.max_payload_bytes = core->MaxPayloadBytes();
        net_config.data_queue_frames = core->DataQueueFrames();
        net_config.control_queue_frames = core->ControlQueueFrames();
        net_config.logger = core->Logger();
        beamedge::net::AsioServer server(net_config, core);
        core->SetPublisher(server.Publisher());

        RUNTIME_CHECK(core->Run(), "beamedge-server", "Failed to start beamformer.");
        std::string error;
        if (!server.Start(&error))
        {
            core->Stop();
            RUNTIME_CHECK(false, "beamedge-server", " network start failed: " + error);
        }

        asio::signal_set signals(server.Io(), SIGINT, SIGTERM);
        signals.async_wait([&server](const asio::error_code &, int)
                           { server.Stop(); });

        std::shared_ptr<beamedge::update::UpdateServer> update_server;
        if (core->UpdatePort() > 0 && !core->UpdateToken().empty() && core->UpdateManagerPtr())
        {
            update_server = std::make_shared<beamedge::update::UpdateServer>(
                core->UpdatePort(), core->UpdateManagerPtr(), core->Logger());
            std::string update_error;
            if (!update_server->Start(&update_error))
            {
                std::cerr << "[beamedge-server] update server start failed: " << update_error << std::endl;
                update_server.reset();
            }
            else
            {
                std::cout << "[server] update listening on port " << core->UpdatePort() << std::endl;
            }
        }

        std::cout << "[server] listening on port " << server.BoundPort()
                  << " (protocol 1, control JSON + binary data push)" << std::endl;
        server.Io().run();
        if (update_server)
            update_server->Stop();
        core->Stop();
        return 0;
    }
    catch (const std::exception &e)
    {
        std::cerr << "[beamedge-server] " << e.what() << std::endl;
        return 1;
    }
}
